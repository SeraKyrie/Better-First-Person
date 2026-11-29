#pragma once

#include "ll/api/mod/NativeMod.h"

#include <array>
#include <cstddef>
#include <mutex>

namespace first_person_body {

struct CameraPosition {
    float vertical = 0.0F;
    float forward = 0.0F;
    float left = 0.0F;
};

enum class CameraMode : std::size_t {
    Normal,
    LookingDown,
    LookingUp,
    Sneaking,
    Swimming,
    Elytra,
    Bow,
    Crossbow,
    Count
};

inline constexpr std::size_t cameraModeCount = static_cast<std::size_t>(CameraMode::Count);

struct FirstPersonBodyConfig {
    int  version = 5;
    bool enabled = true;
    int  menuKey = 0x76;
    bool cameraCollision = true;
    std::array<CameraPosition, cameraModeCount> cameraPositions{{
        {0.0F, 0.4F, 0.0F},
        {0.0F, 0.4F, 0.0F},
        {0.1F, 0.0F, 0.0F},
        {0.1F, 0.4F, 0.0F},
        {0.0F, 0.75F, 0.0F},
        {-0.3F, 2.1F, 0.0F},
        {0.0F, -0.1F, 0.6F},
        {0.3F, 0.4F, 0.0F}
    }};
};

class FirstPersonBodyMod {
public:
    static FirstPersonBodyMod& getInstance();

    FirstPersonBodyMod() : mSelf(*ll::mod::NativeMod::current()) {}

    [[nodiscard]] ll::mod::NativeMod& getSelf() const { return mSelf; }

    bool load();
    bool enable();
    bool disable();
    [[nodiscard]] FirstPersonBodyConfig getSettings() const;
    void updateSettings(FirstPersonBodyConfig settings, bool persist = true);

private:
    ll::mod::NativeMod& mSelf;
    bool mEnabled = true;
    bool mHookInstalled = false;
    mutable std::mutex mConfigMutex;
    FirstPersonBodyConfig mConfig;
};

} // namespace first_person_body
