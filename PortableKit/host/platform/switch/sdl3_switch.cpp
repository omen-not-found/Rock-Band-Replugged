// The part of SDL 3 PortableKit uses, on libnx, for the Nintendo Switch:
// SDL has no Switch port of version 3, and the renderer, the interface and
// ImGui's backend are written against it.
//
// One window (the screen), one gamepad (the console's own controls, handheld
// or the first controller), touch as SDL fingers, and the files and hints
// SDL's callers ask for. Functions no part of PortableKit needs on the Switch
// are in sdl3_switch_stubs.cpp and do nothing.

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <switch.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <strings.h>
#include <mutex>
#include <string>

VkSurfaceKHR portablekit_switch_make_surface();
extern "C" int __system_argc;
extern "C" char **__system_argv;

struct SDL_Window {
    int unused;
};
struct SDL_Gamepad {
    int unused;
};
struct SDL_Joystick {
    int unused;
};

namespace {

constexpr int kWidth = 1280;
constexpr int kHeight = 720;
constexpr SDL_JoystickID kPadId = 1;

SDL_Window g_window;
SDL_Gamepad g_gamepad;
SDL_Joystick g_joystick;
std::mutex g_mutex;
std::deque<SDL_Event> g_events;
std::map<std::string, std::string> g_hints;
PadState g_pad;
bool g_pad_ready = false;
bool g_pad_announced = false;
u64 g_buttons = 0u;
Sint16 g_axes[SDL_GAMEPAD_AXIS_COUNT]{};
bool g_touching[16]{};
float g_touch_x[16]{}, g_touch_y[16]{};
std::string g_error;

struct ButtonMap {
    SDL_GamepadButton button;
    u64 bit;
};
// SDL names buttons by position; a Switch controller's south button is B.
constexpr ButtonMap kButtons[] = {
    {SDL_GAMEPAD_BUTTON_SOUTH, HidNpadButton_B},          {SDL_GAMEPAD_BUTTON_EAST, HidNpadButton_A},
    {SDL_GAMEPAD_BUTTON_WEST, HidNpadButton_Y},           {SDL_GAMEPAD_BUTTON_NORTH, HidNpadButton_X},
    {SDL_GAMEPAD_BUTTON_BACK, HidNpadButton_Minus},       {SDL_GAMEPAD_BUTTON_START, HidNpadButton_Plus},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, HidNpadButton_StickL}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, HidNpadButton_StickR},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, HidNpadButton_L},  {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, HidNpadButton_R},
    {SDL_GAMEPAD_BUTTON_DPAD_UP, HidNpadButton_Up},       {SDL_GAMEPAD_BUTTON_DPAD_DOWN, HidNpadButton_Down},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, HidNpadButton_Left},   {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, HidNpadButton_Right},
};

Uint64 now_ns() { return armTicksToNs(armGetSystemTick()); }

void push(const SDL_Event &event) { g_events.push_back(event); }

void ensure_pad() {
    if (g_pad_ready) return;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&g_pad);
    hidInitializeTouchScreen();
    g_pad_ready = true;
}

Sint16 stick(s32 value) { return static_cast<Sint16>(std::clamp<s32>(value, -32767, 32767)); }

// Reads the controls and turns what changed into events. Called with g_mutex held.
void poll_input() {
    ensure_pad();
    if (!g_pad_announced) {
        g_pad_announced = true;
        SDL_Event event{};
        event.type = SDL_EVENT_GAMEPAD_ADDED;
        event.gdevice.timestamp = now_ns();
        event.gdevice.which = kPadId;
        push(event);
    }
    padUpdate(&g_pad);
    const u64 buttons = padGetButtons(&g_pad);
    const u64 changed = buttons ^ g_buttons;
    for (const ButtonMap &map : kButtons) {
        if ((changed & map.bit) == 0u) continue;
        SDL_Event event{};
        const bool down = (buttons & map.bit) != 0u;
        event.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
        event.gbutton.timestamp = now_ns();
        event.gbutton.which = kPadId;
        event.gbutton.button = static_cast<Uint8>(map.button);
        event.gbutton.down = down;
        push(event);
    }
    g_buttons = buttons;
    const HidAnalogStickState left = padGetStickPos(&g_pad, 0);
    const HidAnalogStickState right = padGetStickPos(&g_pad, 1);
    Sint16 axes[SDL_GAMEPAD_AXIS_COUNT]{};
    axes[SDL_GAMEPAD_AXIS_LEFTX] = stick(left.x);
    axes[SDL_GAMEPAD_AXIS_LEFTY] = stick(-left.y);
    axes[SDL_GAMEPAD_AXIS_RIGHTX] = stick(right.x);
    axes[SDL_GAMEPAD_AXIS_RIGHTY] = stick(-right.y);
    axes[SDL_GAMEPAD_AXIS_LEFT_TRIGGER] = (buttons & HidNpadButton_ZL) != 0u ? 32767 : 0;
    axes[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER] = (buttons & HidNpadButton_ZR) != 0u ? 32767 : 0;
    for (int axis = 0; axis < SDL_GAMEPAD_AXIS_COUNT; ++axis) {
        if (axes[axis] == g_axes[axis]) continue;
        g_axes[axis] = axes[axis];
        SDL_Event event{};
        event.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
        event.gaxis.timestamp = now_ns();
        event.gaxis.which = kPadId;
        event.gaxis.axis = static_cast<Uint8>(axis);
        event.gaxis.value = axes[axis];
        push(event);
    }
    // Touch, as SDL fingers in 0..1 of the screen.
    HidTouchScreenState touch{};
    bool now_touching[16]{};
    if (hidGetTouchScreenStates(&touch, 1) != 0) {
        for (s32 i = 0; i < std::min<s32>(touch.count, 16); ++i) {
            const HidTouchState &t = touch.touches[i];
            const unsigned id = t.finger_id & 15u;
            now_touching[id] = true;
            const float x = static_cast<float>(t.x) / kWidth, y = static_cast<float>(t.y) / kHeight;
            if (g_touching[id] && x == g_touch_x[id] && y == g_touch_y[id]) continue;
            SDL_Event event{};
            event.type = g_touching[id] ? SDL_EVENT_FINGER_MOTION : SDL_EVENT_FINGER_DOWN;
            event.tfinger.timestamp = now_ns();
            event.tfinger.touchID = 1;
            event.tfinger.fingerID = id + 1u;
            event.tfinger.x = x;
            event.tfinger.y = y;
            event.tfinger.dx = g_touching[id] ? x - g_touch_x[id] : 0.0f;
            event.tfinger.dy = g_touching[id] ? y - g_touch_y[id] : 0.0f;
            event.tfinger.pressure = 1.0f;
            event.tfinger.windowID = 1;
            g_touch_x[id] = x;
            g_touch_y[id] = y;
            push(event);
        }
    }
    for (unsigned id = 0; id < 16u; ++id) {
        if (g_touching[id] && !now_touching[id]) {
            SDL_Event event{};
            event.type = SDL_EVENT_FINGER_UP;
            event.tfinger.timestamp = now_ns();
            event.tfinger.touchID = 1;
            event.tfinger.fingerID = id + 1u;
            event.tfinger.x = g_touch_x[id];
            event.tfinger.y = g_touch_y[id];
            event.tfinger.windowID = 1;
            push(event);
        }
        g_touching[id] = now_touching[id];
    }
}

}  // namespace

extern "C" {

// Start-up, errors, time.

SDL_DECLSPEC bool SDLCALL SDL_Init(SDL_InitFlags) { return true; }
SDL_DECLSPEC bool SDLCALL SDL_InitSubSystem(SDL_InitFlags) { return true; }
SDL_DECLSPEC void SDLCALL SDL_QuitSubSystem(SDL_InitFlags) {}
SDL_DECLSPEC void SDLCALL SDL_Quit(void) {}
SDL_DECLSPEC SDL_InitFlags SDLCALL SDL_WasInit(SDL_InitFlags flags) { return flags; }
SDL_DECLSPEC const char *SDLCALL SDL_GetError(void) { return g_error.c_str(); }
SDL_DECLSPEC bool SDLCALL SDL_ClearError(void) {
    g_error.clear();
    return true;
}
SDL_DECLSPEC const char *SDLCALL SDL_GetPlatform(void) { return "Nintendo Switch"; }
SDL_DECLSPEC void SDLCALL SDL_free(void *memory) { std::free(memory); }
SDL_DECLSPEC void *SDLCALL SDL_malloc(size_t size) { return std::malloc(size); }
SDL_DECLSPEC Uint64 SDLCALL SDL_GetTicksNS(void) { return now_ns(); }
SDL_DECLSPEC Uint64 SDLCALL SDL_GetTicks(void) { return now_ns() / 1000000u; }
SDL_DECLSPEC Uint64 SDLCALL SDL_GetPerformanceCounter(void) { return armGetSystemTick(); }
SDL_DECLSPEC Uint64 SDLCALL SDL_GetPerformanceFrequency(void) { return armGetSystemTickFreq(); }
SDL_DECLSPEC void SDLCALL SDL_Delay(Uint32 ms) { svcSleepThread(static_cast<s64>(ms) * 1000000); }
SDL_DECLSPEC void SDLCALL SDL_DelayNS(Uint64 ns) { svcSleepThread(static_cast<s64>(ns)); }
SDL_DECLSPEC void SDLCALL SDL_Log(SDL_PRINTF_FORMAT_STRING const char *format, ...) {
    va_list args;
    va_start(args, format);
    std::vprintf(format, args);
    va_end(args);
    std::printf("\n");
}

// Hints.

SDL_DECLSPEC bool SDLCALL SDL_SetHint(const char *name, const char *value) {
    std::lock_guard lock(g_mutex);
    g_hints[name] = value != nullptr ? value : "";
    return true;
}
SDL_DECLSPEC bool SDLCALL SDL_SetHintWithPriority(const char *name, const char *value, SDL_HintPriority) {
    return SDL_SetHint(name, value);
}
SDL_DECLSPEC bool SDLCALL SDL_ResetHint(const char *name) {
    std::lock_guard lock(g_mutex);
    g_hints.erase(name);
    return true;
}
SDL_DECLSPEC const char *SDLCALL SDL_GetHint(const char *name) {
    std::lock_guard lock(g_mutex);
    const auto it = g_hints.find(name);
    return it != g_hints.end() ? it->second.c_str() : nullptr;
}

// The window: the whole screen.

SDL_DECLSPEC SDL_Window *SDLCALL SDL_CreateWindow(const char *, int, int, SDL_WindowFlags) { return &g_window; }
SDL_DECLSPEC void SDLCALL SDL_DestroyWindow(SDL_Window *) {}
SDL_DECLSPEC SDL_WindowID SDLCALL SDL_GetWindowID(SDL_Window *) { return 1; }
SDL_DECLSPEC SDL_Window *SDLCALL SDL_GetWindowFromID(SDL_WindowID) { return &g_window; }
SDL_DECLSPEC SDL_WindowFlags SDLCALL SDL_GetWindowFlags(SDL_Window *) {
    return SDL_WINDOW_FULLSCREEN | SDL_WINDOW_VULKAN | SDL_WINDOW_INPUT_FOCUS | SDL_WINDOW_MOUSE_FOCUS;
}
SDL_DECLSPEC bool SDLCALL SDL_GetWindowSize(SDL_Window *, int *w, int *h) {
    if (w != nullptr) *w = kWidth;
    if (h != nullptr) *h = kHeight;
    return true;
}
SDL_DECLSPEC bool SDLCALL SDL_GetWindowSizeInPixels(SDL_Window *window, int *w, int *h) { return SDL_GetWindowSize(window, w, h); }
SDL_DECLSPEC bool SDLCALL SDL_SetWindowSize(SDL_Window *, int, int) { return true; }
SDL_DECLSPEC bool SDLCALL SDL_SetWindowFullscreen(SDL_Window *, bool) { return true; }
SDL_DECLSPEC float SDLCALL SDL_GetWindowPixelDensity(SDL_Window *) { return 1.0f; }
SDL_DECLSPEC float SDLCALL SDL_GetWindowDisplayScale(SDL_Window *) { return 1.0f; }
SDL_DECLSPEC SDL_DisplayID SDLCALL SDL_GetDisplayForWindow(SDL_Window *) { return 1; }
SDL_DECLSPEC SDL_DisplayID SDLCALL SDL_GetPrimaryDisplay(void) { return 1; }
SDL_DECLSPEC float SDLCALL SDL_GetDisplayContentScale(SDL_DisplayID) { return 1.0f; }
SDL_DECLSPEC bool SDLCALL SDL_GetDisplayBounds(SDL_DisplayID, SDL_Rect *rect) {
    *rect = SDL_Rect{0, 0, kWidth, kHeight};
    return true;
}
SDL_DECLSPEC bool SDLCALL SDL_GetDisplayUsableBounds(SDL_DisplayID id, SDL_Rect *rect) { return SDL_GetDisplayBounds(id, rect); }
SDL_DECLSPEC const SDL_DisplayMode *SDLCALL SDL_GetCurrentDisplayMode(SDL_DisplayID) {
    static SDL_DisplayMode mode{};
    mode.displayID = 1;
    mode.format = SDL_PIXELFORMAT_RGBA8888;
    mode.w = kWidth;
    mode.h = kHeight;
    mode.pixel_density = 1.0f;
    mode.refresh_rate = 60.0f;
    mode.refresh_rate_numerator = 60;
    mode.refresh_rate_denominator = 1;
    return &mode;
}
SDL_DECLSPEC const SDL_DisplayMode *SDLCALL SDL_GetDesktopDisplayMode(SDL_DisplayID id) { return SDL_GetCurrentDisplayMode(id); }
SDL_DECLSPEC SDL_DisplayOrientation SDLCALL SDL_GetCurrentDisplayOrientation(SDL_DisplayID) { return SDL_ORIENTATION_LANDSCAPE; }
SDL_DECLSPEC SDL_DisplayOrientation SDLCALL SDL_GetNaturalDisplayOrientation(SDL_DisplayID) { return SDL_ORIENTATION_LANDSCAPE; }

SDL_DECLSPEC char const *const *SDLCALL SDL_Vulkan_GetInstanceExtensions(Uint32 *count) {
    static const char *const kNames[] = {"VK_KHR_surface"};
    *count = 1u;
    return kNames;
}
SDL_DECLSPEC bool SDLCALL SDL_Vulkan_CreateSurface(SDL_Window *, VkInstance, const struct VkAllocationCallbacks *,
                                                   VkSurfaceKHR *surface) {
    *surface = portablekit_switch_make_surface();
    return true;
}

// Events.

SDL_DECLSPEC void SDLCALL SDL_PumpEvents(void) {
    std::lock_guard lock(g_mutex);
    poll_input();
}
SDL_DECLSPEC bool SDLCALL SDL_PollEvent(SDL_Event *event) {
    std::lock_guard lock(g_mutex);
    if (g_events.empty()) poll_input();
    if (g_events.empty()) return false;
    if (event != nullptr) *event = g_events.front();
    g_events.pop_front();
    return true;
}
SDL_DECLSPEC bool SDLCALL SDL_WaitEventTimeout(SDL_Event *event, Sint32 timeout_ms) {
    const Uint64 until = now_ns() + static_cast<Uint64>(std::max<Sint32>(timeout_ms, 0)) * 1000000u;
    do {
        if (SDL_PollEvent(event)) return true;
        svcSleepThread(4000000);
    } while (now_ns() < until);
    return false;
}
SDL_DECLSPEC bool SDLCALL SDL_PushEvent(SDL_Event *event) {
    std::lock_guard lock(g_mutex);
    push(*event);
    return true;
}
SDL_DECLSPEC bool SDLCALL SDL_AddEventWatch(SDL_EventFilter, void *) { return true; }
SDL_DECLSPEC void SDLCALL SDL_RemoveEventWatch(SDL_EventFilter, void *) {}

// The gamepad.

SDL_DECLSPEC bool SDLCALL SDL_HasGamepad(void) { return true; }
SDL_DECLSPEC SDL_JoystickID *SDLCALL SDL_GetGamepads(int *count) {
    auto *ids = static_cast<SDL_JoystickID *>(std::malloc(sizeof(SDL_JoystickID) * 2));
    ids[0] = kPadId;
    ids[1] = 0;
    if (count != nullptr) *count = 1;
    return ids;
}
SDL_DECLSPEC SDL_JoystickID *SDLCALL SDL_GetJoysticks(int *count) { return SDL_GetGamepads(count); }
SDL_DECLSPEC bool SDLCALL SDL_IsGamepad(SDL_JoystickID id) { return id == kPadId; }
SDL_DECLSPEC SDL_Gamepad *SDLCALL SDL_OpenGamepad(SDL_JoystickID id) { return id == kPadId ? &g_gamepad : nullptr; }
SDL_DECLSPEC void SDLCALL SDL_CloseGamepad(SDL_Gamepad *) {}
SDL_DECLSPEC SDL_Gamepad *SDLCALL SDL_GetGamepadFromID(SDL_JoystickID id) { return id == kPadId ? &g_gamepad : nullptr; }
SDL_DECLSPEC SDL_JoystickID SDLCALL SDL_GetGamepadID(SDL_Gamepad *) { return kPadId; }
SDL_DECLSPEC SDL_Joystick *SDLCALL SDL_GetGamepadJoystick(SDL_Gamepad *) { return &g_joystick; }
SDL_DECLSPEC SDL_Joystick *SDLCALL SDL_OpenJoystick(SDL_JoystickID) { return &g_joystick; }
SDL_DECLSPEC const char *SDLCALL SDL_GetGamepadName(SDL_Gamepad *) { return "Nintendo Switch"; }
SDL_DECLSPEC const char *SDLCALL SDL_GetGamepadNameForID(SDL_JoystickID) { return "Nintendo Switch"; }
SDL_DECLSPEC const char *SDLCALL SDL_GetJoystickNameForID(SDL_JoystickID) { return "Nintendo Switch"; }
SDL_DECLSPEC SDL_GamepadType SDLCALL SDL_GetGamepadType(SDL_Gamepad *) { return SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO; }
SDL_DECLSPEC SDL_GamepadType SDLCALL SDL_GetGamepadTypeForID(SDL_JoystickID) { return SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO; }
SDL_DECLSPEC bool SDLCALL SDL_GamepadConnected(SDL_Gamepad *) { return true; }
SDL_DECLSPEC bool SDLCALL SDL_GetGamepadButton(SDL_Gamepad *, SDL_GamepadButton button) {
    std::lock_guard lock(g_mutex);
    for (const ButtonMap &map : kButtons)
        if (map.button == button) return (g_buttons & map.bit) != 0u;
    return false;
}
SDL_DECLSPEC Sint16 SDLCALL SDL_GetGamepadAxis(SDL_Gamepad *, SDL_GamepadAxis axis) {
    std::lock_guard lock(g_mutex);
    return axis >= 0 && axis < SDL_GAMEPAD_AXIS_COUNT ? g_axes[axis] : 0;
}
SDL_DECLSPEC SDL_GamepadButtonLabel SDLCALL SDL_GetGamepadButtonLabel(SDL_Gamepad *, SDL_GamepadButton button) {
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return SDL_GAMEPAD_BUTTON_LABEL_B;
    case SDL_GAMEPAD_BUTTON_EAST: return SDL_GAMEPAD_BUTTON_LABEL_A;
    case SDL_GAMEPAD_BUTTON_WEST: return SDL_GAMEPAD_BUTTON_LABEL_Y;
    case SDL_GAMEPAD_BUTTON_NORTH: return SDL_GAMEPAD_BUTTON_LABEL_X;
    default: return SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN;
    }
}
SDL_DECLSPEC bool SDLCALL SDL_GamepadHasSensor(SDL_Gamepad *, SDL_SensorType) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_SetGamepadSensorEnabled(SDL_Gamepad *, SDL_SensorType, bool) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_GetGamepadSensorData(SDL_Gamepad *, SDL_SensorType, float *, int) { return false; }
SDL_DECLSPEC float SDLCALL SDL_GetGamepadSensorDataRate(SDL_Gamepad *, SDL_SensorType) { return 0.0f; }
SDL_DECLSPEC int SDLCALL SDL_GetNumJoystickAxes(SDL_Joystick *) { return SDL_GAMEPAD_AXIS_COUNT; }

SDL_DECLSPEC SDL_GamepadButton SDLCALL SDL_GetGamepadButtonFromString(const char *text) {
    static const char *const kNames[] = {"a", "b", "x", "y", "back", "guide", "start", "leftstick", "rightstick",
                                         "leftshoulder", "rightshoulder", "dpup", "dpdown", "dpleft", "dpright"};
    for (int i = 0; i < static_cast<int>(sizeof(kNames) / sizeof(kNames[0])); ++i)
        if (text != nullptr && strcasecmp(text, kNames[i]) == 0) return static_cast<SDL_GamepadButton>(i);
    return SDL_GAMEPAD_BUTTON_INVALID;
}
SDL_DECLSPEC SDL_GamepadAxis SDLCALL SDL_GetGamepadAxisFromString(const char *text) {
    static const char *const kNames[] = {"leftx", "lefty", "rightx", "righty", "lefttrigger", "righttrigger"};
    for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT; ++i)
        if (text != nullptr && strcasecmp(text, kNames[i]) == 0) return static_cast<SDL_GamepadAxis>(i);
    return SDL_GAMEPAD_AXIS_INVALID;
}

// Keyboard and mouse: the Switch has neither in PortableKit's use.

SDL_DECLSPEC const bool *SDLCALL SDL_GetKeyboardState(int *count) {
    static bool keys[SDL_SCANCODE_COUNT]{};
    if (count != nullptr) *count = SDL_SCANCODE_COUNT;
    return keys;
}
SDL_DECLSPEC SDL_MouseButtonFlags SDLCALL SDL_GetMouseState(float *x, float *y) {
    if (x != nullptr) *x = 0.0f;
    if (y != nullptr) *y = 0.0f;
    return 0u;
}

// Paths and files.

SDL_DECLSPEC const char *SDLCALL SDL_GetBasePath(void) {
    static std::string base = [] {
        std::string path = (__system_argc > 0 && __system_argv[0] != nullptr) ? __system_argv[0] : "sdmc:/switch/";
        const std::size_t slash = path.find_last_of('/');
        return slash != std::string::npos ? path.substr(0, slash + 1) : std::string("sdmc:/switch/");
    }();
    return base.c_str();
}
SDL_DECLSPEC char *SDLCALL SDL_GetPrefPath(const char *, const char *app) {
    std::string path = std::string("sdmc:/switch/") + (app != nullptr ? app : "portablekit") + "/";
    return strdup(path.c_str());
}

struct FileStream {
    std::FILE *file;
};

SDL_DECLSPEC SDL_IOStream *SDLCALL SDL_IOFromFile(const char *path, const char *mode) {
    std::FILE *file = std::fopen(path, mode);
    if (file == nullptr) {
        g_error = std::string("cannot open ") + path;
        return nullptr;
    }
    return reinterpret_cast<SDL_IOStream *>(new FileStream{file});
}
SDL_DECLSPEC Sint64 SDLCALL SDL_GetIOSize(SDL_IOStream *stream) {
    std::FILE *file = reinterpret_cast<FileStream *>(stream)->file;
    const long at = std::ftell(file);
    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    std::fseek(file, at, SEEK_SET);
    return size;
}
SDL_DECLSPEC bool SDLCALL SDL_CloseIO(SDL_IOStream *stream) {
    if (stream == nullptr) return true;
    auto *file = reinterpret_cast<FileStream *>(stream);
    std::fclose(file->file);
    delete file;
    return true;
}
SDL_DECLSPEC void *SDLCALL SDL_LoadFile_IO(SDL_IOStream *stream, size_t *size, bool close) {
    std::FILE *file = reinterpret_cast<FileStream *>(stream)->file;
    const Sint64 total = SDL_GetIOSize(stream);
    auto *data = static_cast<char *>(std::malloc(static_cast<size_t>(total) + 1u));
    const size_t got = std::fread(data, 1u, static_cast<size_t>(total), file);
    data[got] = '\0';
    if (size != nullptr) *size = got;
    if (close) SDL_CloseIO(stream);
    return data;
}

// Dialogs: printed to the log, as nobody can answer them.

SDL_DECLSPEC bool SDLCALL SDL_ShowSimpleMessageBox(SDL_MessageBoxFlags, const char *title, const char *message, SDL_Window *) {
    std::printf("[message] %s: %s\n", title != nullptr ? title : "", message != nullptr ? message : "");
    return true;
}
SDL_DECLSPEC bool SDLCALL SDL_ShowMessageBox(const SDL_MessageBoxData *data, int *button) {
    std::printf("[message] %s: %s\n", data->title != nullptr ? data->title : "", data->message != nullptr ? data->message : "");
    if (button != nullptr) *button = data->numbuttons > 0 ? data->buttons[0].buttonID : -1;
    return true;
}

}  // extern "C"
