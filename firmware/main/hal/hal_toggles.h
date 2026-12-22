// Adapted from ThisIsBenny's StackChan PR #31.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace hal_toggles {

inline constexpr const char* NVS_NAMESPACE = "feature_toggles";
inline constexpr const char* MASK_KEY      = "visible_mask";

// The original menu positions are persisted both as warm-boot targets and as
// visibility bits. Never reuse a retired position for a different app.
enum class App : uint8_t { AiAgent = 0, Setup = 6 };

inline constexpr int warm_boot_index(App app)
{
    return static_cast<int>(app);
}

struct ToggleInfo {
    App app;
    const char* key;
    const char* display_name;
};

// Keep these keys compatible with the original PR's saved preferences.
inline constexpr std::array<ToggleInfo, 1> TOGGLE_LIST = {{
    {App::AiAgent, "ai_agent", "Agent.ai"},
}};
inline constexpr size_t TOGGLE_COUNT = TOGGLE_LIST.size();
using ToggleStates                   = std::array<bool, TOGGLE_COUNT>;

// Older versions wrote six visibility bits. Only Agent.ai is still toggleable.
inline constexpr uint8_t VALID_MASK = 0x3f;

inline constexpr ToggleStates decode_mask(uint8_t mask)
{
    ToggleStates states{};
    for (size_t i = 0; i < TOGGLE_COUNT; ++i)
        states[i] = (mask & (1u << warm_boot_index(TOGGLE_LIST[i].app))) != 0;
    return states;
}

inline constexpr uint8_t encode_mask(const ToggleStates& states)
{
    uint8_t mask = 0;
    for (size_t i = 0; i < TOGGLE_COUNT; ++i) {
        if (states[i]) mask |= 1u << warm_boot_index(TOGGLE_LIST[i].app);
    }
    return mask;
}

inline constexpr ToggleStates default_states()
{
    return decode_mask(VALID_MASK);
}

// Associate persistent feature keys with actual Mooncake IDs at installation.
// Neither translated display names nor filtered menu positions identify an app.
inline std::array<int, warm_boot_index(App::Setup) + 1> registered_app_ids = {-1, -1, -1, -1, -1, -1, -1};
inline void register_app_id(App app, int app_id)
{
    const auto index = static_cast<size_t>(app);
    if (index < registered_app_ids.size()) registered_app_ids[index] = app_id;
}

inline int warm_boot_app_id(int index)
{
    if (index < 0 || static_cast<size_t>(index) >= registered_app_ids.size()) return -1;
    return registered_app_ids[index];
}

inline bool is_app_enabled(int app_id, const ToggleStates& states)
{
    for (size_t i = 0; i < TOGGLE_COUNT; ++i) {
        if (app_id >= 0 && registered_app_ids[static_cast<size_t>(TOGGLE_LIST[i].app)] == app_id) return states[i];
    }
    // SETUP and other apps are never hidden by these preferences.
    return true;
}

// Load failures leave safe defaults. Saving never initializes or erases NVS.
bool load_states(ToggleStates& states);
bool save_states(const ToggleStates& states);

}  // namespace hal_toggles
