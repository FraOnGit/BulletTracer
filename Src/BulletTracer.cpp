#include "BulletTracer.h"
#include "BulletTracerScan.h"

#include <Globals.h>
#include <Hooks.h>
#include <IconsMaterialDesign.h>
#include <IRenderer.h>
#include <Logging.h>

#include <Windows.h>

#include <Glacier/Enums.h>
#include <Glacier/SExternalReferences.h>
#include <Glacier/SGameUpdateEvent.h>
#include <Glacier/ZEntityManager.h>
#include <Glacier/ZGameLoopManager.h>
#include <Glacier/ZHM5CrippleBox.h>
#include <Glacier/ZHitman5.h>
#include <Glacier/ZModule.h>
#include <Glacier/ZResource.h>
#include <Glacier/ZScene.h>

#include <algorithm>
#include <cmath>

namespace {
constexpr const char* kVersion = "1.1.0";

// No game addresses are written here: when the game starts, the mod finds the projectile's vtable by its
// class name and checks that its slot 25 is the set-up it knows (Src/BulletTracerScan.h), so a game update
// that only moves code around does not break it.

// Where the projectile is now, measured in flight: +0xf8 of that interface (+0xe4, the translation of
// its starting matrix at +0xc0, stays where the shot left the gun).
constexpr size_t kPositionOffset = 0xf8;

// The ammo the shot was fired with, an eAmmoType, at +0xc of that interface. Read in Ghidra, game
// 3.290.1 (the same code in 3.300.0 and 3.300.1):
// the weapon's firing code (0x140708980 in 3.300.1) asks the weapon for its ammo type (IFirearm slot 30, GetAmmoType)
// and hands it to the set-up at +0x64 of the parameters; the set-up copies it here, and the projectile's
// own slot 28 just returns it.
constexpr size_t kAmmoTypeOffset = 0xc;

constexpr int kUpdatePriority = 1;

// A point every 2 cm at most, and a shot that has not moved for half a second of game time has landed.
// Game time, not frames: with the game paused (freecam) a dart in the air stands still but has not landed.
constexpr size_t kMaxTraces = 500;
constexpr size_t kMaxStoredPoints = 100000;

constexpr float kMinStep = 0.02f;
constexpr float kStillSecondsToLand = 0.5f;
constexpr float kMaxFlightSeconds = 30.f;

using SetUpFn = void (*)(void*, void*);

BulletTracer* g_Instance = nullptr;
SetUpFn g_Original = nullptr;

// No C++ objects in here: __try does not mix with destructors.
bool ReadPosition(const void* p_Projectile, uintptr_t p_VTable, float p_Out[3]) {
    __try {
        if (*static_cast<const uintptr_t*>(p_Projectile) != p_VTable) {
            return false;
        }

        const auto* s_Pos = reinterpret_cast<const float*>(static_cast<const char*>(p_Projectile) + kPositionOffset);
        p_Out[0] = s_Pos[0];
        p_Out[1] = s_Pos[1];
        p_Out[2] = s_Pos[2];
        return std::isfinite(p_Out[0]) && std::isfinite(p_Out[1]) && std::isfinite(p_Out[2]);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

float Distance(const SVector3& a, const SVector3& b) {
    const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// The game's sections that can be read from start to end: the search must never touch a hole.
GameScan::Image LoadedGameImage() {
    GameScan::Image s_Image = GameScan::FromLoaded(GetModuleHandleA(nullptr));

    const auto s_Unreadable = [](const GameScan::Section& p_Section) {
        for (uintptr_t a = p_Section.Start; a < p_Section.End;) {
            MEMORY_BASIC_INFORMATION s_Info {};

            if (!VirtualQuery(reinterpret_cast<const void*>(a), &s_Info, sizeof(s_Info)) ||
                s_Info.State != MEM_COMMIT || (s_Info.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
                return true;
            }

            a = reinterpret_cast<uintptr_t>(s_Info.BaseAddress) + s_Info.RegionSize;
        }

        return false;
    };

    s_Image.Sections.erase(
        std::remove_if(s_Image.Sections.begin(), s_Image.Sections.end(), s_Unreadable), s_Image.Sections.end()
    );
    return s_Image;
}

// Only for a projectile the game has just set up: the hook is on this very class's vtable, so the object
// is a ZHM5Projectile of the build the offsets were read in, and the set-up has just written the field.
eAmmoType ReadAmmoType(const void* p_Projectile) {
    return *reinterpret_cast<const eAmmoType*>(static_cast<const char*>(p_Projectile) + kAmmoTypeOffset);
}

// The three dart ammo types of the game. Everything else, whatever number it is, is another shot.
bool IsDartAmmo(eAmmoType p_Ammo) {
    return p_Ammo == eAmmoType::eAmmoDartTranquilizer || p_Ammo == eAmmoType::eAmmoDartEmetic ||
        p_Ammo == eAmmoType::eAmmoDartCure;
}
} // namespace

BulletTracer::~BulletTracer() {
    RemoveHook();

    // Unloading the mod does not clear the scene; release our active ammo override now.
    DisableInfiniteAmmo();

    const ZMemberDelegate<BulletTracer, void(const SGameUpdateEvent&)> s_Delegate(this, &BulletTracer::OnFrameUpdate);
    Globals::GameLoopManager->UnregisterFrameUpdate(s_Delegate, kUpdatePriority, EUpdateMode::eUpdatePlayMode);

    g_Instance = nullptr;
}

void BulletTracer::Init() {
    g_Instance = this;
    Hooks::ZEntitySceneContext_ClearScene->AddDetour(this, &BulletTracer::OnClearScene);
}

void BulletTracer::OnEngineInitialized() {
    m_Enabled = GetSettingBool("general", "enabled", true);
    m_AlwaysVisible = GetSettingBool("general", "window_always_visible", false);
    m_UseDepth = GetSettingBool("general", "use_depth", false);
    m_AllShots = GetSettingBool("general", "all_shots", false);

    const ZMemberDelegate<BulletTracer, void(const SGameUpdateEvent&)> s_Delegate(this, &BulletTracer::OnFrameUpdate);
    Globals::GameLoopManager->RegisterFrameUpdate(s_Delegate, kUpdatePriority, EUpdateMode::eUpdatePlayMode);

    InstallHook();
}

// Swaps slot 25 of the projectile's vtable for ours, once the search has found the vtable and recognised the
// set-up in that slot. If it has not (a game update that changed the code itself), the mod stays off rather
// than patch the wrong thing.
void BulletTracer::InstallHook() {
    BulletTracerScan::Addresses s_Addresses;

    if (const char* s_Missing = BulletTracerScan::Resolve(LoadedGameImage(), s_Addresses)) {
        Logger::Error("[BulletTracer] {} was not found in this build of the game (game updated?). Not hooking.", s_Missing);
        return;
    }

    auto** s_Slot = reinterpret_cast<void**>(s_Addresses.ProjectileVTable) + BulletTracerScan::kSetUpSlot;

    if (reinterpret_cast<uintptr_t>(*s_Slot) != s_Addresses.SetUp) {
        Logger::Error("[BulletTracer] The projectile's slot 25 is not the set-up found (another mod?). Not hooking.");
        return;
    }

    m_ProjectileVTable = s_Addresses.ProjectileVTable;

    DWORD s_Old = 0;

    if (!VirtualProtect(s_Slot, sizeof(void*), PAGE_READWRITE, &s_Old)) {
        Logger::Error("[BulletTracer] Could not unprotect the projectile's vtable.");
        return;
    }

    g_Original = reinterpret_cast<SetUpFn>(*s_Slot);
    *s_Slot = reinterpret_cast<void*>(&BulletTracer::ProjectileSetUp);
    VirtualProtect(s_Slot, sizeof(void*), s_Old, &s_Old);

    m_Slot = s_Slot;
    m_HookOk = true;
}

void BulletTracer::RemoveHook() {
    if (!m_Slot || !g_Original) {
        return;
    }

    DWORD s_Old = 0;

    if (VirtualProtect(m_Slot, sizeof(void*), PAGE_READWRITE, &s_Old)) {
        *m_Slot = reinterpret_cast<void*>(g_Original);
        VirtualProtect(m_Slot, sizeof(void*), s_Old, &s_Old);
    }

    m_Slot = nullptr;
    m_HookOk = false;
}

// The game sets the shot up as usual; afterwards its address goes on the list for the frame update, with
// what the shot is. That is read now, from the ammo type the set-up has just stored in the projectile:
// by the frame update the same projectile may already have been set up again for another shot.
void BulletTracer::ProjectileSetUp(void* p_This, void* p_Params) {
    g_Original(p_This, p_Params);

    if (g_Instance && g_Instance->m_Enabled) {
        const EKind s_Kind = IsDartAmmo(ReadAmmoType(p_This)) ? EKind::Dart : EKind::Bullet;

        std::scoped_lock s_Lock(g_Instance->m_Mutex);
        g_Instance->m_NewProjectiles.push_back({ p_This, s_Kind });
    }
}

void BulletTracer::OnFrameUpdate(const SGameUpdateEvent& p_UpdateEvent) {
    const float s_Delta = static_cast<float>(p_UpdateEvent.m_GameTimeDelta.ToSeconds());

    // Read here, on the game's own update, for the window to show.
    const auto s_Hitman = SDK()->GetLocalPlayer();
    m_HitmanInfiniteAmmo = s_Hitman && s_Hitman.m_pInterfaceRef->IsInfiniteAmmoEnabled();

    if (!m_Enabled) {
        UpdateDisabled();
        return;
    }

    UpdateTraces(s_Delta);
}

// The "Enabled" tick has just been changed in the window. Off means off for everything the mod does: its
// infinite ammo goes at once, with the tracing, and does not come back by itself when the mod is enabled
// again.
void BulletTracer::OnEnabledChanged() {
    SetSettingBool("general", "enabled", m_Enabled);

    if (!m_Enabled) {
        DisableInfiniteAmmo();
        StopTracing();
    }
}

// A frame with the mod's "Enabled" off: nothing of ours stays active. The window has already taken the
// ammo override away when the tick was removed; this is the same thing again for whatever way a box of
// ours could still be there. If the window is busy with the box right now, on its own thread, it is being
// done already: try_lock, so this thread never waits for that one.
void BulletTracer::UpdateDisabled() {
    if (std::unique_lock s_AmmoLock(m_AmmoMutex, std::try_to_lock); s_AmmoLock.owns_lock()) {
        RemoveCrippleBox();
        m_InfiniteAmmo = false;
    }

    // Again on every frame: the hook may have queued one last shot just as the tick came off.
    StopTracing();
}

// The mod is off: the shots waiting for the frame update are dropped, and the ones still in the air end
// where they are. With the hook not listening their projectiles can be reused for shots this mod never
// sees, and a line picked up again later would jump to wherever those went. The lines drawn so far stay.
void BulletTracer::StopTracing() {
    std::scoped_lock s_Lock(m_Mutex);
    m_NewProjectiles.clear();

    for (auto& s_Trace : m_Traces) {
        s_Trace.Flying = false;
        s_Trace.Projectile = nullptr;
    }
}

void BulletTracer::UpdateTraces(float p_Delta) {
    std::scoped_lock s_Lock(m_Mutex);
    const uintptr_t s_VTable = m_ProjectileVTable;

    // The shots already in the air. With the game paused no game time passes: nothing moves, and nothing
    // may count as landed.
    if (p_Delta > 0.f) {
        for (auto& s_Trace : m_Traces) {
            if (!s_Trace.Flying) {
                continue;
            }

            // SetUp has already reset reused objects. Never sample the next shot into this line.
            const bool s_Reused = std::any_of(
                m_NewProjectiles.begin(), m_NewProjectiles.end(),
                [&s_Trace](const NewProjectile& p_New) { return p_New.Projectile == s_Trace.Projectile; }
            );

            if (s_Reused) {
                s_Trace.Flying = false;
                s_Trace.Projectile = nullptr;
                continue;
            }

            s_Trace.Age += p_Delta;
            float s_Pos[3];
            bool s_Ended = s_Trace.Age > kMaxFlightSeconds || !ReadPosition(s_Trace.Projectile, s_Trace.VTable, s_Pos);

            if (!s_Ended) {
                const SVector3 s_Point(s_Pos[0], s_Pos[1], s_Pos[2]);

                if (s_Trace.Points.empty() || Distance(s_Trace.Points.back(), s_Point) >= kMinStep) {
                    s_Trace.Points.push_back(s_Point);
                    s_Trace.StillTime = 0.f;
                }
                else {
                    s_Trace.StillTime += p_Delta;
                    s_Ended = s_Trace.StillTime >= kStillSecondsToLand;
                }
            }

            if (s_Ended) {
                s_Trace.Flying = false;
                s_Trace.Projectile = nullptr;
            }
        }
    }

    TrimTraces();

    // The new shots, after the others, so they start with no time of their own on the clock.
    for (const NewProjectile& s_New : m_NewProjectiles) {
        void* const s_Projectile = s_New.Projectile;

        // The game reuses projectiles: a new shot from the same one ends the old line.
        for (auto& s_Trace : m_Traces) {
            if (s_Trace.Flying && s_Trace.Projectile == s_Projectile) {
                s_Trace.Flying = false;
                s_Trace.Projectile = nullptr;
            }
        }

        // Counted here, once, as what the hook read when the shot was set up: also a shot that never
        // moves, or one whose line is evicted at once, has been seen.
        Trace s_Trace;
        s_Trace.Projectile = s_Projectile;
        s_Trace.VTable = s_VTable;
        s_Trace.Kind = s_New.Kind;
        ++(s_New.Kind == EKind::Dart ? m_DartsSeen : m_BulletsSeen);

        float s_Pos[3];

        if (ReadPosition(s_Projectile, s_VTable, s_Pos)) {
            s_Trace.Points.emplace_back(s_Pos[0], s_Pos[1], s_Pos[2]);
        }

        m_Traces.push_back(std::move(s_Trace));
        TrimTraces();
    }

    m_NewProjectiles.clear();
}

// Called with m_Mutex held. Prefer completed traces, then drop the oldest active
// trace if necessary so a burst of in-flight shots cannot bypass the budgets.
void BulletTracer::TrimTraces() {
    size_t s_Points = 0;
    for (const auto& s_Trace : m_Traces) {
        s_Points += s_Trace.Points.size();
    }

    while (m_Traces.size() > kMaxTraces || s_Points > kMaxStoredPoints) {
        auto s_Oldest = std::find_if(m_Traces.begin(), m_Traces.end(),
            [](const Trace& p_Trace) { return !p_Trace.Flying; });
        if (s_Oldest == m_Traces.end()) {
            s_Oldest = m_Traces.begin();
        }
        s_Points -= s_Oldest->Points.size();
        m_Traces.erase(s_Oldest);
    }
}

void BulletTracer::OnDrawMenu() {
    if (ImGui::Button(ICON_MD_GPS_FIXED " BULLET TRACER")) {
        m_ShowWindow = !m_ShowWindow;
    }
}

void BulletTracer::OnDrawUI(bool p_HasFocus) {
    if (!m_ShowWindow || (!p_HasFocus && !m_AlwaysVisible)) {
        return;
    }

    ImGui::PushFont(SDK()->GetImGuiBlackFont());
    const auto s_Expanded = ImGui::Begin("Bullet Tracer", &m_ShowWindow);
    ImGui::PushFont(SDK()->GetImGuiRegularFont());

    if (s_Expanded) {
        if (ImGui::Checkbox("Enabled", &m_Enabled)) {
            OnEnabledChanged();
        }

        const bool s_TracingEnabled = m_Enabled;

        if (ImGui::Checkbox("Window always visible (also with the mod menu closed)", &m_AlwaysVisible)) {
            SetSettingBool("general", "window_always_visible", m_AlwaysVisible);
        }

        if (ImGui::Checkbox("Use depth rendering", &m_UseDepth)) {
            SetSettingBool("general", "use_depth", m_UseDepth);
        }
        ImGui::TextDisabled("On: walls hide traces. Off: traces show through walls.");

        if (ImGui::Checkbox("Trace all shots including bullets", &m_AllShots)) {
            SetSettingBool("general", "all_shots", m_AllShots);
        }

        // Only on a click, with the level loaded, as the Player mod does it: never saved, and off again on
        // the next level. Making it at load time, as soon as 47 exists, took the game down.
        // The tick shows what the game says too: ammo left infinite by something else can be turned off here.
        // With the mod not enabled the control is greyed out: it still shows the game's state, but the mod
        // touches nothing while it is off.
        bool s_InfiniteAmmo = m_InfiniteAmmo || m_HitmanInfiniteAmmo;

        ImGui::BeginDisabled(!s_TracingEnabled);

        if (ImGui::Checkbox("Infinite ammo", &s_InfiniteAmmo)) {
            m_InfiniteAmmo = s_InfiniteAmmo;
            SetInfiniteAmmo();
        }

        ImGui::EndDisabled();

        ImGui::ColorEdit4("Line color", m_Color, ImGuiColorEditFlags_NoInputs);

        if (ImGui::Button("Clear the lines")) {
            std::scoped_lock s_Lock(m_Mutex);
            m_Traces.clear();
        }

        ImGui::TextDisabled("History: up to 500 shots / 100,000 points. Old traces expire automatically.");

        ImGui::Separator();

        if (!m_HookOk) {
            ImGui::TextWrapped("Not active: the game's projectile code was not recognised in this build (game updated?).");
        }
        else {
            std::scoped_lock s_Lock(m_Mutex);
            ImGui::Text(
                "Darts seen: %d   Other shots: %d   Lines: %d", m_DartsSeen, m_BulletsSeen,
                static_cast<int>(m_Traces.size())
            );
        }

        ImGui::TextDisabled("Bullet Tracer v%s", kVersion);
    }

    ImGui::PopFont();
    ImGui::End();
    ImGui::PopFont();
}

void BulletTracer::OnDraw3D(IRenderer* p_Renderer) {
    if (!m_UseDepth) {
        DrawTraces(p_Renderer);
    }
}

void BulletTracer::OnDepthDraw3D(IRenderer* p_Renderer) {
    if (m_UseDepth) {
        DrawTraces(p_Renderer);
    }
}

// Without "Trace all shots" only the shots fired with dart ammo are drawn.
void BulletTracer::DrawTraces(IRenderer* p_Renderer) {
    if (!m_Enabled) {
        return;
    }

    const SVector4 s_Color(m_Color[0], m_Color[1], m_Color[2], m_Color[3]);
    std::scoped_lock s_Lock(m_Mutex);

    for (const auto& s_Trace : m_Traces) {
        if (!m_AllShots && s_Trace.Kind != EKind::Dart) {
            continue;
        }

        for (size_t i = 1; i < s_Trace.Points.size(); ++i) {
            p_Renderer->DrawLine3D(s_Trace.Points[i - 1], s_Trace.Points[i], s_Color, s_Color);
        }
    }
}

// Infinite ammo is a cripple box with limited ammo turned off, as the Player mod makes it. The game keeps
// its cripple boxes on a list and recomputes 47's abilities from that list only when a box is activated or
// deactivated (Ghidra: ZHM5CrippleBox slots 6 and 7, recompute at 0x1404027d0). A box's destructor just
// takes it off the list, so a box deleted without Deactivate first, by hand or by the level ending, leaves
// the ammo infinite until the game is closed: that is why the box is always deactivated here before it goes.
void BulletTracer::SetInfiniteAmmo() {
    std::scoped_lock s_AmmoLock(m_AmmoMutex);
    auto s_Hitman = SDK()->GetLocalPlayer();

    if (!m_InfiniteAmmo) {
        RemoveCrippleBox();

        // Still infinite, with no box of ours: left so by a box deleted without Deactivate (version 1.0.0
        // on a level restart, or another mod). A box switched on and off makes the game recompute the
        // ammo from the boxes that are left, which brings it back to normal.
        if (s_Hitman && s_Hitman.m_pInterfaceRef->IsInfiniteAmmoEnabled() && CreateCrippleBox()) {
            if (auto* s_CrippleBox = m_CrippleBoxEntity.QueryInterface<ZHM5CrippleBox>()) {
                s_CrippleBox->m_bActivateOnStart = true;
                s_CrippleBox->m_rHitmanCharacter = s_Hitman;
                s_CrippleBox->m_bLimitedAmmo = true;
                s_CrippleBox->Activate(0);
            }

            RemoveCrippleBox();
        }

        return;
    }

    if (s_Hitman && (m_CrippleBoxEntity || CreateCrippleBox())) {
        if (auto* s_CrippleBox = m_CrippleBoxEntity.QueryInterface<ZHM5CrippleBox>()) {
            s_CrippleBox->m_bActivateOnStart = true;
            s_CrippleBox->m_rHitmanCharacter = s_Hitman;
            s_CrippleBox->m_bLimitedAmmo = false;
            s_CrippleBox->Activate(0);
        }
    }

    // No box could be made (no level loaded, for one): the tick goes back off.
    if (!m_CrippleBoxEntity) {
        m_InfiniteAmmo = false;
    }
}

// Takes away the infinite ammo this mod has turned on, and only that: ammo made infinite by another mod
// or by the game is not ours to touch here (unticking "Infinite ammo" by hand is what resets that).
// Safe to call at any time and any number of times: with no box of ours there is nothing to do.
void BulletTracer::DisableInfiniteAmmo() {
    std::scoped_lock s_AmmoLock(m_AmmoMutex);
    RemoveCrippleBox();
    m_InfiniteAmmo = false;
}

bool BulletTracer::CreateCrippleBox() {
    const auto s_Scene = Globals::Hitman5Module->m_pEntitySceneContext->m_pScene;

    if (!s_Scene) {
        return false;
    }

    constexpr auto s_CrippleBoxId = ResId<"[modules:/zhm5cripplebox.class].pc_entitytype">;

    TResourcePtr<ZTemplateEntityFactory> s_Factory;
    Globals::ResourceManager->GetResourcePtr(s_Factory, s_CrippleBoxId, 0);

    if (!s_Factory) {
        return false;
    }

    SExternalReferences s_ExternalRefs;

    Functions::ZEntityManager_NewEntity->Call(
        Globals::EntityManager, m_CrippleBoxEntity, "", s_Factory, s_Scene.m_entityRef, s_ExternalRefs, -1
    );

    return static_cast<bool>(m_CrippleBoxEntity);
}

// Deactivate first, so that the game recomputes the ammo without this box; then delete it.
// Called with m_AmmoMutex held.
void BulletTracer::RemoveCrippleBox() {
    if (!m_CrippleBoxEntity) {
        return;
    }

    if (auto* s_CrippleBox = m_CrippleBoxEntity.QueryInterface<ZHM5CrippleBox>()) {
        s_CrippleBox->Deactivate(0);
    }

    Functions::ZEntityManager_DeleteEntity->Call(Globals::EntityManager, m_CrippleBoxEntity, {});
    m_CrippleBoxEntity = {};
}

// A new scene (another level, or the same one restarted): the old lines belong to a place that is gone.
// The box is switched off here, while 47 and the scene are still there: left to the scene, it would be
// deleted without Deactivate and the ammo would stay infinite.
DEFINE_PLUGIN_DETOUR(BulletTracer, void, OnClearScene, ZEntitySceneContext* th, bool p_FullyUnloadScene) {
    DisableInfiniteAmmo();
    m_HitmanInfiniteAmmo = false;

    std::scoped_lock s_Lock(m_Mutex);
    m_Traces.clear();
    m_NewProjectiles.clear();

    return HookResult<void>(HookAction::Continue());
}

DEFINE_ZHM_PLUGIN(BulletTracer);
