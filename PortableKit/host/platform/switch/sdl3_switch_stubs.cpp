// SDL 3 functions that PortableKit's code calls but that mean nothing on the
// Switch (keyboard, mouse, cursor, clipboard, sensors, dialogs, virtual
// joysticks). Each does nothing and reports failure. See sdl3_switch.cpp.
//
// The declarations come from SDL's own headers; the bodies were generated
// from the list of functions the Switch build left unresolved.

#include <SDL3/SDL.h>

#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif

extern "C" {

SDL_DECLSPEC SDL_JoystickID SDLCALL SDL_AttachVirtualJoystick(const SDL_VirtualJoystickDesc *desc) { return {}; }
SDL_DECLSPEC bool SDLCALL SDL_CaptureMouse(bool enabled) { return false; }
SDL_DECLSPEC SDL_Cursor * SDLCALL SDL_CreateSystemCursor(SDL_SystemCursor id) { return nullptr; }
SDL_DECLSPEC void SDLCALL SDL_DestroyCursor(SDL_Cursor *cursor) {}
SDL_DECLSPEC char * SDLCALL SDL_GetClipboardText(void) { return nullptr; }
SDL_DECLSPEC const char * SDLCALL SDL_GetCurrentVideoDriver(void) { return "switch"; }
SDL_DECLSPEC SDL_MouseButtonFlags SDLCALL SDL_GetGlobalMouseState(float *x, float *y) { return {}; }
SDL_DECLSPEC SDL_Window * SDLCALL SDL_GetKeyboardFocus(void) { return nullptr; }
SDL_DECLSPEC SDL_Keycode SDLCALL SDL_GetKeyFromName(const char *name) { return {}; }
SDL_DECLSPEC SDL_Keycode SDLCALL SDL_GetKeyFromScancode(SDL_Scancode scancode, SDL_Keymod modstate, bool key_event) { return {}; }
SDL_DECLSPEC const char * SDLCALL SDL_GetKeyName(SDL_Keycode key) { return ""; }
SDL_DECLSPEC SDL_Window * SDLCALL SDL_GetMouseFocus(void) { return nullptr; }
SDL_DECLSPEC SDL_Scancode SDLCALL SDL_GetScancodeFromKey(SDL_Keycode key, SDL_Keymod *modstate) { return {}; }
SDL_DECLSPEC bool SDLCALL SDL_GetSensorData(SDL_Sensor *sensor, float *data, int num_values) { return false; }
SDL_DECLSPEC const char * SDLCALL SDL_GetSensorName(SDL_Sensor *sensor) { return nullptr; }
SDL_DECLSPEC SDL_SensorID * SDLCALL SDL_GetSensors(int *count) { return nullptr; }
SDL_DECLSPEC SDL_SensorType SDLCALL SDL_GetSensorTypeForID(SDL_SensorID instance_id) { return {}; }
SDL_DECLSPEC int SDLCALL SDL_GetVersion(void) { return SDL_VERSION; }
SDL_DECLSPEC bool SDLCALL SDL_GetWindowPosition(SDL_Window *window, int *x, int *y) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_GetWindowRelativeMouseMode(SDL_Window *window) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_HasClipboardText(void) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_HasScreenKeyboardSupport(void) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_HideCursor(void) { return false; }
SDL_DECLSPEC SDL_Sensor * SDLCALL SDL_OpenSensor(SDL_SensorID instance_id) { return nullptr; }
SDL_DECLSPEC bool SDLCALL SDL_OpenURL(const char *url) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_SendJoystickVirtualSensorData(SDL_Joystick *joystick, SDL_SensorType type, Uint64 sensor_timestamp, const float *data, int num_values) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_SetClipboardText(const char *text) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_SetCursor(SDL_Cursor *cursor) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_SetJoystickVirtualAxis(SDL_Joystick *joystick, int axis, Sint16 value) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_SetJoystickVirtualButton(SDL_Joystick *joystick, int button, bool down) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_SetTextInputArea(SDL_Window *window, const SDL_Rect *rect, int cursor) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_SetWindowRelativeMouseMode(SDL_Window *window, bool enabled) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_ShowCursor(void) { return false; }
SDL_DECLSPEC void SDLCALL SDL_ShowOpenFileDialog(SDL_DialogFileCallback callback, void *userdata, SDL_Window *window, const SDL_DialogFileFilter *filters, int nfilters, const char *default_location, bool allow_many) {}
SDL_DECLSPEC void SDLCALL SDL_ShowOpenFolderDialog(SDL_DialogFileCallback callback, void *userdata, SDL_Window *window, const char *default_location, bool allow_many) {}
SDL_DECLSPEC bool SDLCALL SDL_StartTextInput(SDL_Window *window) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_StopTextInput(SDL_Window *window) { return false; }
SDL_DECLSPEC bool SDLCALL SDL_TextInputActive(SDL_Window *window) { return false; }
SDL_DECLSPEC void SDLCALL SDL_WarpMouseInWindow(SDL_Window *window, float x, float y) {}

}  // extern "C"
