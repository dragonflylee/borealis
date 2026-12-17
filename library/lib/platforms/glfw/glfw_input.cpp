/*
    Copyright 2021 natinusala
    Copyright 2021 XITRIX

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

        http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.
*/

#include <borealis/core/application.hpp>
#include <borealis/core/logger.hpp>
#include <borealis/platforms/desktop/desktop_platform.hpp>
#include <borealis/platforms/glfw/glfw_input.hpp>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <unistd.h>

#if defined(__linux__)
#include <linux/input-event-codes.h>
#endif

namespace brls
{

#define GLFW_GAMEPAD_BUTTON_NONE SIZE_MAX
#define GLFW_GAMEPAD_BUTTON_MAX 15
#define GLFW_GAMEPAD_AXIS_MAX 6

// LT and RT do not exist here because they are axes
static const size_t GLFW_BUTTONS_MAPPING[GLFW_GAMEPAD_BUTTON_MAX] = {
    BUTTON_A, // GLFW_GAMEPAD_BUTTON_A
    BUTTON_B, // GLFW_GAMEPAD_BUTTON_B
    BUTTON_X, // GLFW_GAMEPAD_BUTTON_X
    BUTTON_Y, // GLFW_GAMEPAD_BUTTON_Y
    BUTTON_LB, // GLFW_GAMEPAD_BUTTON_LEFT_BUMPER
    BUTTON_RB, // GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER
    BUTTON_BACK, // GLFW_GAMEPAD_BUTTON_BACK
    BUTTON_START, // GLFW_GAMEPAD_BUTTON_START
    BUTTON_GUIDE, // GLFW_GAMEPAD_BUTTON_GUIDE
    BUTTON_LSB, // GLFW_GAMEPAD_BUTTON_LEFT_THUMB
    BUTTON_RSB, // GLFW_GAMEPAD_BUTTON_RIGHT_THUMB
    BUTTON_UP, // GLFW_GAMEPAD_BUTTON_DPAD_UP
    BUTTON_RIGHT, // GLFW_GAMEPAD_BUTTON_DPAD_RIGHT
    BUTTON_DOWN, // GLFW_GAMEPAD_BUTTON_DPAD_DOWN
    BUTTON_LEFT, // GLFW_GAMEPAD_BUTTON_DPAD_LEFT
};

static const size_t GLFW_AXIS_MAPPING[GLFW_GAMEPAD_AXIS_MAX] = {
    LEFT_X,
    LEFT_Y,
    RIGHT_X,
    RIGHT_Y,
    LEFT_Z,
    RIGHT_Z,
};

static short controllersCount = 0;

static void glfwJoystickCallback(int jid, int event)
{
    if (event == GLFW_CONNECTED)
    {
        Logger::info("glfw: joystick {} connected", jid);

        if (glfwJoystickIsGamepad(jid))
        {
            Logger::info("glfw: joystick {} is gamepad: \"{}\"", jid, glfwGetGamepadName(jid));
        }

        controllersCount++;
    }
    else if (event == GLFW_DISCONNECTED)
    {
        Logger::info("glfw: joystick {} disconnected", jid);

        if (controllersCount > 0) controllersCount--;
    }
    Application::setActiveEvent(true);
}

#ifdef GLFW_TOUCH
#define GLFW_STICKY 4
static RawTouchState touchState = { 0, 0, { 0, 0 } };
static int touchStateStatus = GLFW_RELEASE;
static bool touchUpdate = false;

static inline int getTouchState()
{
    if (touchStateStatus == GLFW_STICKY)
    {
        touchStateStatus = GLFW_RELEASE;
        // Try to ignore the touch end event as this can lead to a smaller calculation of scrolling acceleration
        int res = touchUpdate ? GLFW_PRESS : GLFW_RELEASE;
        touchUpdate = false;
        return res;
    }
    else
    {
        touchUpdate = false;
        return touchStateStatus;
    }
}

static void glfwTouchCallback(GLFWwindow* window, int touch, int action, double xpos, double ypos)
{
    float scaleFactor = 1.0f / Application::windowScale;
    touchState.fingerId   = 0;
    touchState.pressed    = action != GLFW_RELEASE;
    touchState.position.x = (float)(xpos * scaleFactor);
    touchState.position.y = (float)(ypos * scaleFactor);
    touchStateStatus      = touchState.pressed ? GLFW_PRESS : GLFW_STICKY;
    touchUpdate          |= touchState.pressed;
    Application::setActiveEvent(true);
}
#endif

// Keys tapped between two polls are latched so they still produce one step.
static bool stickyKeys[GLFW_KEY_LAST + 1] = {};

static inline bool stickyKeyDown(GLFWwindow* window, int key)
{
    bool down = glfwGetKey(window, key) != 0;
    if (key >= 0 && key <= GLFW_KEY_LAST && stickyKeys[key])
    {
        stickyKeys[key] = false;
        down            = true;
    }
    return down;
}

// Map remote/media scancodes GLFW reports as unknown keys
static int translateScancode(int key, int scancode)
{
    if (key != GLFW_KEY_UNKNOWN)
        return key;

#if defined(__linux__)
    // evdev scancode of each key; X11 keycodes have an offset of +8
#if GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4)
    const int platform = glfwGetPlatform();
    if (platform != GLFW_PLATFORM_X11 && platform != GLFW_PLATFORM_WAYLAND)
        return key;
    if (platform == GLFW_PLATFORM_X11)
        scancode -= 8;
#else
    if (scancode > 0xFF)
        scancode -= 8;
#endif
    switch (scancode)
    {
        case KEY_BACK: return BRLS_KBD_KEY_BACK;
        case KEY_PLAYPAUSE: return BRLS_KBD_KEY_MEDIA_PLAY_PAUSE;
        case KEY_NEXTSONG: return BRLS_KBD_KEY_MEDIA_NEXT;
        case KEY_PREVIOUSSONG: return BRLS_KBD_KEY_MEDIA_PREV;
        case KEY_STOPCD: return BRLS_KBD_KEY_MEDIA_STOP;
        case KEY_HOMEPAGE: return BRLS_KBD_KEY_MEDIA_HOME;
        case KEY_REFRESH: return BRLS_KBD_KEY_MEDIA_REFRESH;
        default: return key;
    }
#elif defined(_WIN32)
    switch (scancode)
    {
        case 0x16A: return BRLS_KBD_KEY_BACK;
        case 0x122: return BRLS_KBD_KEY_MEDIA_PLAY_PAUSE;
        case 0x119: return BRLS_KBD_KEY_MEDIA_NEXT;
        case 0x110: return BRLS_KBD_KEY_MEDIA_PREV;
        case 0x124: return BRLS_KBD_KEY_MEDIA_STOP;
        case 0x132: return BRLS_KBD_KEY_MEDIA_HOME;
        case 0x167: return BRLS_KBD_KEY_MEDIA_REFRESH;
        default: return key;
    }
#else
    return key;
#endif
}

void GLFWInputManager::keyboardCallback(GLFWwindow* window, int key, int scancode, int action, int mods)
{
    auto* self = (GLFWInputManager*)Application::getPlatform()->getInputManager();
    if (action == GLFW_PRESS && key >= 0 && key <= GLFW_KEY_LAST)
        stickyKeys[key] = true;
    KeyState state {};
    state.key            = (BrlsKeyboardScancode)translateScancode(key, scancode);
    state.mods           = mods;
    state.pressed        = action != GLFW_RELEASE;
    self->setExtraKeyState(state.key, state.pressed);
    const char* key_name = glfwGetKeyName(key, scancode);
    if (key_name != NULL)
        Logger::debug("Key: {} / Code: {} / Action: {}", key_name, key, action);
    else
        Logger::debug("Scan: {:#x} / Code: {} / Action: {}", scancode, key, action);
    self->getKeyboardKeyStateChanged()->fire(state);
    Application::setActiveEvent(true);
}

void GLFWInputManager::scrollCallback(GLFWwindow* window, double xoffset, double yoffset)
{
    auto* self = (GLFWInputManager*)Application::getPlatform()->getInputManager();
#if defined(_WIN32) || defined(__linux__)
    self->scrollOffset.x += xoffset * 30;
    self->scrollOffset.y += yoffset * 30;
#else
    self->scrollOffset.x += xoffset * 10;
    self->scrollOffset.y += yoffset * 10;
#endif
    self->getMouseScrollOffsetChanged()->fire(Point(xoffset, yoffset));
    Application::setActiveEvent(true);
}

void GLFWInputManager::cursorCallback(GLFWwindow* window, double x, double y)
{
    auto* self = (GLFWInputManager*)Application::getPlatform()->getInputManager();
    if (self->pointerLocked)
    {
        int width, height;
        glfwGetWindowSize(self->window, &width, &height);

        int hWidth  = width / 2;
        int hHeight = height / 2;

        Point localPointerOffset;

        localPointerOffset.x = (x - hWidth); // / Application::windowScale;
        localPointerOffset.y = (y - hHeight); // / Application::windowScale;

        self->pointerOffsetBuffer.x += (x - hWidth); // / Application::windowScale;
        self->pointerOffsetBuffer.y += (y - hHeight); // / Application::windowScale;

        self->getMouseCusorOffsetChanged()->fire(localPointerOffset);
        glfwSetCursorPos(self->window, hWidth, hHeight);
    }
}

GLFWInputManager::GLFWInputManager(GLFWwindow* window)
    : window(window)
{
    if (access(DesktopPlatform::GAMEPAD_DB.c_str(), F_OK) == -1)
    {
        brls::Logger::warning("Cannot find custom gamepad db, (Searched at: {})",
            DesktopPlatform::GAMEPAD_DB);
    }
    else
    {
        const std::string mappings = loadFileContents(DesktopPlatform::GAMEPAD_DB);
        brls::Logger::info("Load custom gamepad db: {}", DesktopPlatform::GAMEPAD_DB);
        glfwUpdateGamepadMappings(mappings.c_str());
    }

    glfwSetJoystickCallback(glfwJoystickCallback);
    glfwSetScrollCallback(window, scrollCallback);
    glfwSetCursorPosCallback(window, cursorCallback);
    glfwSetKeyCallback(window, keyboardCallback);
#ifdef GLFW_TOUCH
    if (glfwTouchInputSupported())
    {
        glfwSetInputMode(window, GLFW_TOUCH, GLFW_TRUE);
        glfwSetTouchCallback(window, glfwTouchCallback);
    }
#endif

    for (int i = 0; i < GAMEPADS_MAX; i++)
    {
        const char* guid = glfwGetJoystickGUID(i);
        if (guid)
            Logger::info("glfw: joystick {} GUID {}", i, guid);
        if (glfwJoystickIsGamepad(i))
        {
            Logger::info("glfw: joystick {} connected", i);
            Logger::info("glfw: joystick {} is gamepad: \"{}\"", i, glfwGetGamepadName(i));
            controllersCount++;
        }
    }

    Application::getRunLoopEvent()->subscribe([this]()
        {
#if defined(_WIN32) || defined(__linux__)
        // smooth scroll
        if(fabs(scrollOffset.y) < 1) scrollOffset.y = 0;
        else scrollOffset.y *= 0.8;
        if(fabs(scrollOffset.x) < 1) scrollOffset.x = 0;
        else scrollOffset.x *= 0.8;
#else
        scrollOffset.x  = 0;
        scrollOffset.y  = 0;
#endif
        pointerOffset.x = 0;
        pointerOffset.y = 0; });
}

short GLFWInputManager::getControllersConnectedCount()
{
    return controllersCount;
}

void GLFWInputManager::updateUnifiedControllerState(ControllerState* state)
{
    for (size_t i = 0; i < _BUTTON_MAX; i++)
        state->buttons[i] = false;

    for (size_t i = 0; i < _AXES_MAX; i++)
        state->axes[i] = 0;

    // Remote navigation injection (GMCA_NAV_PIPE): one token per file read, for a few frames.
    static const char* navPipe = std::getenv("GMCA_NAV_PIPE");
    if (navPipe)
    {
        static int injBtn = -1, injFrames = 0;
        if (injFrames <= 0)
        {
            injBtn = -1;
            if (std::FILE* f = std::fopen(navPipe, "r"))
            {
                char tok[16] = {};
                if (std::fgets(tok, sizeof(tok), f))
                {
                    for (char* p = tok; *p; ++p)
                        if (*p == '\n' || *p == '\r') { *p = 0; break; }
                    if (!std::strcmp(tok, "up")) injBtn = BUTTON_UP;
                    else if (!std::strcmp(tok, "down")) injBtn = BUTTON_DOWN;
                    else if (!std::strcmp(tok, "left")) injBtn = BUTTON_LEFT;
                    else if (!std::strcmp(tok, "right")) injBtn = BUTTON_RIGHT;
                    else if (!std::strcmp(tok, "a")) injBtn = BUTTON_A;
                    else if (!std::strcmp(tok, "b")) injBtn = BUTTON_B;
                    else if (!std::strcmp(tok, "x")) injBtn = BUTTON_X;
                    else if (!std::strcmp(tok, "y")) injBtn = BUTTON_Y;
                }
                std::fclose(f);
                if (injBtn >= 0) injFrames = 2;
                if (std::FILE* t = std::fopen(navPipe, "w")) std::fclose(t); // consume token
            }
        }
        if (injFrames > 0 && injBtn >= 0)
        {
            state->buttons[injBtn] = true;
            if (injBtn == BUTTON_UP) state->buttons[BUTTON_NAV_UP] = true;
            else if (injBtn == BUTTON_DOWN) state->buttons[BUTTON_NAV_DOWN] = true;
            else if (injBtn == BUTTON_LEFT) state->buttons[BUTTON_NAV_LEFT] = true;
            else if (injBtn == BUTTON_RIGHT) state->buttons[BUTTON_NAV_RIGHT] = true;
            injFrames--;
        }
    }

    if (!glfwGetWindowAttrib(window, GLFW_FOCUSED))
    {
        // Drop held extra keys, no release arrives while unfocused
        extraKeyState = 0;
        return;
    }

    for (int i = 0; i < GAMEPADS_MAX; i++)
    {
        ControllerState localState {};
        updateControllerState(&localState, i);

        for (size_t i = 0; i < _BUTTON_MAX; i++)
            state->buttons[i] |= localState.buttons[i];

        for (size_t i = 0; i < _AXES_MAX; i++)
        {
            state->axes[i] += localState.axes[i];

            if (state->axes[i] < -1)
                state->axes[i] = -1;
            else if (state->axes[i] > 1)
                state->axes[i] = 1;
        }
    }

    // Add keyboard keys on top of gamepad buttons
    if (Application::isSwapInputKeys()) {
        state->buttons[BUTTON_B] |= stickyKeyDown(this->window, GLFW_KEY_KP_ENTER);
        state->buttons[BUTTON_B] |= stickyKeyDown(this->window, GLFW_KEY_ENTER);
        state->buttons[BUTTON_A] |= stickyKeyDown(this->window, GLFW_KEY_ESCAPE);
        state->buttons[BUTTON_A] |= getKeyboardKeyState(BRLS_KBD_KEY_BACK);
        state->buttons[BUTTON_A] |= glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;
    } else {
        state->buttons[BUTTON_A] |= stickyKeyDown(this->window, GLFW_KEY_KP_ENTER);
        state->buttons[BUTTON_A] |= stickyKeyDown(this->window, GLFW_KEY_ENTER);
        state->buttons[BUTTON_B] |= stickyKeyDown(this->window, GLFW_KEY_ESCAPE);
        state->buttons[BUTTON_B] |= getKeyboardKeyState(BRLS_KBD_KEY_BACK);
        state->buttons[BUTTON_B] |= glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;
    }
    state->buttons[BUTTON_X] |= (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_MIDDLE) == GLFW_PRESS);
    state->buttons[BUTTON_X] |= glfwGetKey(this->window, GLFW_KEY_MENU) != 0;

    // Media keys from remotes and media keyboards
    state->buttons[BUTTON_START] |= getKeyboardKeyState(BRLS_KBD_KEY_MEDIA_PLAY_PAUSE);
    state->buttons[BUTTON_LB] |= getKeyboardKeyState(BRLS_KBD_KEY_MEDIA_PREV);
    state->buttons[BUTTON_RB] |= getKeyboardKeyState(BRLS_KBD_KEY_MEDIA_NEXT);

    // PgUp/PgDn are the page keys on remote controls
    state->buttons[BUTTON_LT] |= glfwGetKey(this->window, GLFW_KEY_PAGE_UP) != 0;
    state->buttons[BUTTON_RT] |= glfwGetKey(this->window, GLFW_KEY_PAGE_DOWN) != 0;

    state->buttons[BUTTON_UP] |= stickyKeyDown(this->window, GLFW_KEY_UP);
    state->buttons[BUTTON_RIGHT] |= stickyKeyDown(this->window, GLFW_KEY_RIGHT);
    state->buttons[BUTTON_DOWN] |= stickyKeyDown(this->window, GLFW_KEY_DOWN);
    state->buttons[BUTTON_LEFT] |= stickyKeyDown(this->window, GLFW_KEY_LEFT);

    state->buttons[BUTTON_NAV_UP] |= state->buttons[BUTTON_UP];
    state->buttons[BUTTON_NAV_RIGHT] |= state->buttons[BUTTON_RIGHT];
    state->buttons[BUTTON_NAV_DOWN] |= state->buttons[BUTTON_DOWN];
    state->buttons[BUTTON_NAV_LEFT] |= state->buttons[BUTTON_LEFT];
}

void GLFWInputManager::updateControllerState(ControllerState* state, int controller)
{
    // Get gamepad state
    GLFWgamepadstate glfwState = {};
    glfwGetGamepadState(controller, &glfwState);

    for (size_t i = 0; i < GLFW_GAMEPAD_BUTTON_MAX; i++)
    {
        // Translate GLFW gamepad to borealis controller
        size_t brlsButton          = GLFW_BUTTONS_MAPPING[i];
        state->buttons[brlsButton] = (bool)glfwState.buttons[i];
    }

    state->buttons[BUTTON_LT] = glfwState.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] > 0.1f;
    state->buttons[BUTTON_RT] = glfwState.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] > 0.1f;

    state->buttons[BUTTON_NAV_UP]    = glfwState.axes[GLFW_GAMEPAD_AXIS_LEFT_Y] < -0.5f || glfwState.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y] < -0.5f || state->buttons[BUTTON_UP];
    state->buttons[BUTTON_NAV_RIGHT] = glfwState.axes[GLFW_GAMEPAD_AXIS_LEFT_X] > 0.5f || glfwState.axes[GLFW_GAMEPAD_AXIS_RIGHT_X] > 0.5f || state->buttons[BUTTON_RIGHT];
    state->buttons[BUTTON_NAV_DOWN]  = glfwState.axes[GLFW_GAMEPAD_AXIS_LEFT_Y] > 0.5f || glfwState.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y] > 0.5f || state->buttons[BUTTON_DOWN];
    state->buttons[BUTTON_NAV_LEFT]  = glfwState.axes[GLFW_GAMEPAD_AXIS_LEFT_X] < -0.5f || glfwState.axes[GLFW_GAMEPAD_AXIS_RIGHT_X] < -0.5f || state->buttons[BUTTON_LEFT];

    for (size_t i = 0; i < GLFW_GAMEPAD_AXIS_MAX; i++)
    {
        state->axes[GLFW_AXIS_MAPPING[i]] = glfwState.axes[i];
    }
}

bool GLFWInputManager::getKeyboardKeyState(BrlsKeyboardScancode key)
{
    // Extra keys cannot be queried with glfwGetKey
    if (key >= BRLS_KBD_KEY_BACK && key < BRLS_KBD_KEY_LAST)
        return getExtraKeyState(key);

    return glfwGetKey(this->window, key);
}

void GLFWInputManager::setExtraKeyState(BrlsKeyboardScancode key, bool pressed)
{
    if (key < BRLS_KBD_KEY_BACK || key >= BRLS_KBD_KEY_LAST)
        return;

    const uint64_t bit = 1ull << (key - BRLS_KBD_KEY_BACK);
    if (pressed)
        this->extraKeyState |= bit;
    else
        this->extraKeyState &= ~bit;
}

bool GLFWInputManager::getExtraKeyState(BrlsKeyboardScancode key) const
{
    if (key < BRLS_KBD_KEY_BACK || key >= BRLS_KBD_KEY_LAST)
        return false;

    return (this->extraKeyState >> (key - BRLS_KBD_KEY_BACK)) & 1ull;
}

void GLFWInputManager::updateTouchStates(std::vector<RawTouchState>* states)
{
#ifdef GLFW_TOUCH
    if (getTouchState()) {
        touchState.pressed = true;
        states->push_back(touchState);
    }
#endif
}

void GLFWInputManager::updateMouseStates(RawMouseState* state)
{
    double x, y;
    glfwGetCursorPos(this->window, &x, &y);

    state->leftButton   = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
    state->middleButton = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_MIDDLE) == GLFW_PRESS;
    state->rightButton  = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;

    state->position.x = x / Application::windowScale;
    state->position.y = y / Application::windowScale;
    state->offset = pointerOffset;
    state->scroll = scrollOffset;
}

void GLFWInputManager::setPointerLock(bool lock)
{
    pointerLocked = lock;

    int state = lock ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL;
    glfwSetInputMode(window, GLFW_CURSOR, state);
}

void GLFWInputManager::runloopStart()
{
    pointerOffset         = pointerOffsetBuffer;
    pointerOffsetBuffer.x = 0;
    pointerOffsetBuffer.y = 0;
}

void GLFWInputManager::sendRumble(unsigned short controller, unsigned short lowFreqMotor, unsigned short highFreqMotor)
{
}

};
