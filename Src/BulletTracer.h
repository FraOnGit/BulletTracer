#pragma once

#include <cstdint>
#include <mutex>
#include <vector>

#include "IPluginInterface.h"

#include <Glacier/ZEntity.h>
#include <Glacier/ZMath.h>

/**
 * BulletTracer - draws the path of the shots fired in the game. By default only the darts (Sieker,
 * tranquilizer pistol, Serpent's Bite and the like), which are not instant hits but real projectiles that
 * drop; with "Trace all shots" every other shot too.
 *
 * Each shot is a ZHM5Projectile of the game's own. Its set-up method (slot 25 of its vtable) is redirected
 * here for a moment, to learn the projectile's address and the ammo it was fired with; from then on its
 * position is read every frame (+0xf8 of that interface, found by watching its memory in flight) and
 * added to the line until it stops moving. The lines stay until cleared or evicted by the history limits.
 *
 * Darts and bullets are told apart by the ammo type the game itself stores in the projectile when it sets
 * the shot up (+0xc of that interface), never by how far or how fast the shot is seen to travel: a bullet
 * stopped by a wall right in front of the gun moves as little per frame as a dart does.
 */
class BulletTracer : public IPluginInterface {
public:
    ~BulletTracer() override;

    void Init() override;
    void OnEngineInitialized() override;
    void OnDrawMenu() override;
    void OnDrawUI(bool p_HasFocus) override;
    void OnDraw3D(IRenderer* p_Renderer) override;
    void OnDepthDraw3D(IRenderer* p_Renderer) override;

private:
    enum class EKind {
        Dart,
        Bullet, // Every other shot.
    };

    // A shot the hook has seen set up, waiting for the frame update: what it is was read there and then.
    struct NewProjectile {
        void* Projectile = nullptr;
        EKind Kind = EKind::Bullet;
    };

    struct Trace {
        void* Projectile = nullptr;
        uintptr_t VTable = 0;
        std::vector<SVector3> Points;
        bool Flying = true;
        float StillTime = 0.f; // Game time without moving: while the game is paused it does not pass.
        float Age = 0.f;       // Game time since the shot.
        EKind Kind = EKind::Bullet;
    };

    void OnFrameUpdate(const SGameUpdateEvent& p_UpdateEvent);
    void InstallHook();
    void RemoveHook();
    void UpdateTraces(float p_Delta);
    void UpdateDisabled();
    void OnEnabledChanged();
    void StopTracing();
    void TrimTraces();
    void DrawTraces(IRenderer* p_Renderer);
    void SetInfiniteAmmo();
    void DisableInfiniteAmmo();
    bool CreateCrippleBox();
    void RemoveCrippleBox();

    static void ProjectileSetUp(void* p_This, void* p_Params);

    DECLARE_PLUGIN_DETOUR(BulletTracer, void, OnClearScene, ZEntitySceneContext* th, bool p_FullyUnloadScene);

    // Settings.
    bool m_ShowWindow = false;
    bool m_Enabled = true;
    bool m_AlwaysVisible = false;
    bool m_UseDepth = false;
    bool m_AllShots = false;
    bool m_InfiniteAmmo = false;
    float m_Color[4] = { 1.f, 0.35f, 0.1f, 1.f };

    // The hook.
    uintptr_t m_ProjectileVTable = 0; // Found when the game starts (BulletTracerScan.h).
    void** m_Slot = nullptr;
    bool m_HookOk = false;

    // Shots.
    std::mutex m_Mutex;
    std::vector<NewProjectile> m_NewProjectiles; // Filled by the hook, emptied on the frame update.
    std::vector<Trace> m_Traces;
    int m_DartsSeen = 0;
    int m_BulletsSeen = 0;

    // Infinite ammo, as the Player mod does it. The window and the game's update can both take the box
    // away, each on its own thread: m_AmmoMutex is held around everything that touches the box.
    std::mutex m_AmmoMutex;
    ZEntityRef m_CrippleBoxEntity;
    bool m_HitmanInfiniteAmmo = false; // What the game says now, read on each frame update.
};

DECLARE_ZHM_PLUGIN(BulletTracer)
