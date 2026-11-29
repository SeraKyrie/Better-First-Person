#include "mod/SettingsMenu.h"

#include "mod/FirstPersonBody.h"

#include "ll/api/event/EventBus.h"
#include "ll/api/event/input/KeyInputEvent.h"
#include "ll/api/event/input/MouseInputEvent.h"
#include "ll/api/event/render/UIRenderEvent.h"
#include "ll/api/memory/Hook.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/game/IMinecraftGame.h"
#include "mc/client/gui/CaretMeasureData.h"
#include "mc/client/gui/Font.h"
#include "mc/client/gui/FontHandle.h"
#include "mc/client/gui/GuiData.h"
#include "mc/client/gui/FontRepository.h"
#include "mc/client/gui/TextAlignment.h"
#include "mc/client/gui/TextMeasureData.h"
#include "mc/client/gui/screens/SceneFactory.h"
#include "mc/client/gui/screens/ScreenView.h"
#include "mc/client/gui/screens/UIScene.h"
#include "mc/client/gui/screens/interfaces/ISceneStack.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/deps/core/math/Color.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/input/MouseAction.h"
#include "mc/deps/input/RectangleArea.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace first_person_body::settings_menu {
namespace {

constexpr float sliderMinimum = -3.0F;
constexpr float sliderMaximum = 3.0F;
constexpr float panelWidth = 440.0F;
constexpr float panelHeight = 266.0F;
constexpr std::array<std::string_view, cameraModeCount> modeNames{
    "Normal",
    "Looking down",
    "Looking up",
    "Sneaking",
    "Swimming",
    "Elytra / gliding",
    "Drawing bow",
    "Crossbow"
};
constexpr std::array<std::string_view, 3> sliderNames{"Forward / back", "Left / right", "Up / down"};

struct Bounds {
    float left;
    float right;
    float top;
    float bottom;

    [[nodiscard]] bool contains(float x, float y) const {
        return x >= left && x <= right && y >= top && y <= bottom;
    }
};

struct SliderGeometry {
    float labelY;
    float trackLeft;
    float trackRight;
    float trackY;
};

std::mutex menuMutex;
std::array<ll::event::ListenerPtr, 4> listeners;
bool menuOpen = false;
bool capturingKey = false;
bool worldActive = false;
bool settingsDirty = false;
bool menuClosing = false;
int selectedMode = 0;
int activeSlider = -1;
int heldToggleKey = -1;
float screenWidth = 0.0F;
float screenHeight = 0.0F;
float displayedInverseScale = 1.0F;
IClientInstance* client = nullptr;
std::shared_ptr<AbstractScene> menuScene;
std::shared_ptr<AbstractScene> retiredScene;
thread_local ScreenView* menuRenderView = nullptr;

std::string keyName(int keyCode) {
    UINT scanCode = MapVirtualKeyA(static_cast<UINT>(keyCode), MAPVK_VK_TO_VSC);
    LONG keyData = static_cast<LONG>(scanCode << 16);
    if (keyCode == VK_LEFT || keyCode == VK_RIGHT || keyCode == VK_UP || keyCode == VK_DOWN
        || keyCode == VK_INSERT || keyCode == VK_DELETE || keyCode == VK_HOME || keyCode == VK_END
        || keyCode == VK_PRIOR || keyCode == VK_NEXT) {
        keyData |= 1L << 24;
    }

    std::array<char, 64> name{};
    int length = GetKeyNameTextA(keyData, name.data(), static_cast<int>(name.size()));
    if (length > 0) {
        return std::string(name.data(), static_cast<std::size_t>(length));
    }
    return std::format("Key {}", keyCode);
}

Font* defaultFont(MinecraftUIRenderContext& context) {
    auto handle = context.mClient.getMinecraftGame_DEPRECATED().getFontRepository()->getFontFromFontType("default");
    auto const& font = static_cast<std::shared_ptr<Font> const&>(handle.mDefaultFont);
    return font.get();
}

void drawText(
    MinecraftUIRenderContext& context,
    Font& font,
    float x,
    float y,
    float width,
    std::string text,
    mce::Color color
) {
    constexpr float lineHeight = 16.0F;
    constexpr auto alignment = ui::TextAlignment::Left;
    TextMeasureData const measure{1.0F, 0.0F, true, false, false, alignment};
    CaretMeasureData const caret{-1, false};
    context.drawText(
        font,
        RectangleArea{x, x + width, y, y + lineHeight},
        std::move(text),
        color,
        1.0F,
        alignment,
        measure,
        caret
    );
}

Bounds menuBounds() {
    float width = std::min(panelWidth, std::max(240.0F, screenWidth - 24.0F));
    float height = std::min(panelHeight, std::max(230.0F, screenHeight - 24.0F));
    float left = (screenWidth - width) * 0.5F;
    float top = (screenHeight - height) * 0.5F;
    return {left, left + width, top, top + height};
}

Bounds collisionToggleBounds(Bounds const& panel) {
    return {panel.right - 132.0F, panel.right - 42.0F, panel.top + 2.0F, panel.top + 23.0F};
}

SliderGeometry sliderGeometry(Bounds const& panel, int row) {
    float rowTop = panel.top + 67.0F + static_cast<float>(row) * 36.0F;
    return {rowTop, panel.left + 142.0F, panel.right - 64.0F, rowTop + 18.0F};
}

float sliderValueAt(float x, SliderGeometry const& geometry) {
    float fraction = std::clamp((x - geometry.trackLeft) / (geometry.trackRight - geometry.trackLeft), 0.0F, 1.0F);
    float value = sliderMinimum + fraction * (sliderMaximum - sliderMinimum);
    return std::round(value * 20.0F) / 20.0F;
}

CameraPosition& selectedPosition(FirstPersonBodyConfig& settings) {
    return settings.cameraPositions[static_cast<std::size_t>(selectedMode)];
}

float& selectedAxis(CameraPosition& position, int slider) {
    switch (slider) {
    case 0:
        return position.forward;
    case 1:
        return position.left;
    default:
        return position.vertical;
    }
}

void persistCurrentSettings() {
    if (!settingsDirty) {
        return;
    }
    FirstPersonBodyMod::getInstance().updateSettings(FirstPersonBodyMod::getInstance().getSettings(), true);
    settingsDirty = false;
}

void setSliderValue(int slider, float x, bool persist) {
    auto& mod = FirstPersonBodyMod::getInstance();
    auto settings = mod.getSettings();
    auto& position = selectedPosition(settings);
    float& axis = selectedAxis(position, slider);
    float const value = sliderValueAt(x, sliderGeometry(menuBounds(), slider));
    if (std::abs(axis - value) < 0.0001F) {
        return;
    }
    axis = value;
    mod.updateSettings(std::move(settings), persist);
    settingsDirty = !persist;
}

void drawMenu(MinecraftUIRenderContext& context, ScreenView const& view) {
    screenWidth = view.mSize.get().x;
    screenHeight = view.mSize.get().y;

    Bounds const panel = menuBounds();
    float width = panel.right - panel.left;
    Font* font = defaultFont(context);
    if (font == nullptr) {
        return;
    }

    auto settings = FirstPersonBodyMod::getInstance().getSettings();
    auto background = mce::Color{0.035F, 0.045F, 0.065F, 1.0F};
    auto header = mce::Color{0.12F, 0.28F, 0.43F, 1.0F};
    auto white = mce::Color{0.94F, 0.96F, 1.0F, 1.0F};
    auto muted = mce::Color{0.68F, 0.73F, 0.80F, 1.0F};
    auto accent = mce::Color{0.28F, 0.66F, 0.92F, 1.0F};
    context.fillRectangle(RectangleArea{panel.left, panel.right, panel.top, panel.bottom}, background, 0.96F);
    context.fillRectangle(RectangleArea{panel.left, panel.right, panel.top, panel.top + 25.0F}, header, 1.0F);
    Bounds const collisionToggle = collisionToggleBounds(panel);
    context.fillRectangle(
        RectangleArea{
            collisionToggle.left,
            collisionToggle.right,
            collisionToggle.top,
            collisionToggle.bottom
        },
        settings.cameraCollision ? accent : muted,
        0.9F
    );
    std::string title = width < 330.0F
        ? "Camera"
        : width < 400.0F ? "Camera Settings" : "Better First Person Camera Settings";
    drawText(
        context,
        *font,
        panel.left + 12.0F,
        panel.top + 5.0F,
        collisionToggle.left - panel.left - 20.0F,
        title,
        white
    );
    drawText(
        context,
        *font,
        collisionToggle.left + 4.0F,
        collisionToggle.top + 3.0F,
        collisionToggle.right - collisionToggle.left - 8.0F,
        settings.cameraCollision ? "Block: ON" : "Block: OFF",
        white
    );
    drawText(context, *font, panel.right - 34.0F, panel.top + 5.0F, 24.0F, "[X]", white);

    Bounds const previousButton{panel.left + 15.0F, panel.left + 47.0F, panel.top + 32.0F, panel.top + 58.0F};
    Bounds const nextButton{panel.right - 47.0F, panel.right - 15.0F, panel.top + 32.0F, panel.top + 58.0F};
    context.fillRectangle(
        RectangleArea{previousButton.left, previousButton.right, previousButton.top, previousButton.bottom},
        header,
        0.9F
    );
    context.fillRectangle(
        RectangleArea{nextButton.left, nextButton.right, nextButton.top, nextButton.bottom},
        header,
        0.9F
    );
    drawText(context, *font, previousButton.left + 10.0F, previousButton.top + 5.0F, 16.0F, "<", white);
    drawText(context, *font, nextButton.left + 10.0F, nextButton.top + 5.0F, 16.0F, ">", white);
    drawText(
        context,
        *font,
        panel.left + 55.0F,
        panel.top + 37.0F,
        width - 110.0F,
        std::format("Mode {} / {}: {}", selectedMode + 1, cameraModeCount, modeNames[selectedMode]),
        white
    );

    auto const& position = selectedPosition(settings);
    std::array<float, 3> values{position.forward, position.left, position.vertical};
    for (int row = 0; row < 3; ++row) {
        SliderGeometry const geometry = sliderGeometry(panel, row);
        float valueFraction = (values[row] - sliderMinimum) / (sliderMaximum - sliderMinimum);
        float knobX = geometry.trackLeft + valueFraction * (geometry.trackRight - geometry.trackLeft);
        float centerX = (geometry.trackLeft + geometry.trackRight) * 0.5F;
        drawText(context, *font, panel.left + 14.0F, geometry.labelY, 124.0F, std::string(sliderNames[row]), white);
        drawText(
            context,
            *font,
            panel.right - 58.0F,
            geometry.labelY,
            50.0F,
            std::format("{:+.2f}", values[row]),
            white
        );
        context.fillRectangle(
            RectangleArea{geometry.trackLeft, geometry.trackRight, geometry.trackY - 3.0F, geometry.trackY + 3.0F},
            mce::Color{0.20F, 0.24F, 0.30F, 1.0F},
            1.0F
        );
        context.fillRectangle(
            RectangleArea{std::min(centerX, knobX), std::max(centerX, knobX), geometry.trackY - 3.0F, geometry.trackY + 3.0F},
            accent,
            1.0F
        );
        context.fillRectangle(
            RectangleArea{knobX - 4.0F, knobX + 4.0F, geometry.trackY - 8.0F, geometry.trackY + 8.0F},
            white,
            1.0F
        );
    }

    Bounds const keyButton{panel.left + 135.0F, panel.right - 14.0F, panel.top + 189.0F, panel.top + 214.0F};
    context.fillRectangle(
        RectangleArea{keyButton.left, keyButton.right, keyButton.top, keyButton.bottom},
        header,
        0.9F
    );
    auto config = FirstPersonBodyMod::getInstance().getSettings();
    std::string keyText = capturingKey ? "Press a key to bind (Esc cancels)"
                                      : std::format("Menu key: {}  [click to change]", keyName(config.menuKey));
    drawText(context, *font, panel.left + 14.0F, keyButton.top + 5.0F, 116.0F, "Open menu key", white);
    drawText(context, *font, keyButton.left + 8.0F, keyButton.top + 5.0F, keyButton.right - keyButton.left - 16.0F, keyText, white);
    drawText(
        context,
        *font,
        panel.left + 14.0F,
        panel.bottom - 34.0F,
        width - 28.0F,
        "Drag sliders with the mouse. Forward + / Left + / Up + (blocks). Esc closes.",
        muted
    );

    context.flushImages(mce::Color{1.0F, 1.0F, 1.0F, 1.0F}, 1.0F, HashedString{"ui_fillColor"});
    context.flushText(0.0F, std::nullopt);
}

Bedrock::NotNullNonOwnerPtr<ISceneStack> sceneStack(IClientInstance& current) {
    return current.getSceneFactory().mUseClientInstanceStack ? current.getClientSceneStack() : current.getMainSceneStack();
}

bool ownsTop() {
    return client && menuScene && sceneStack(*client)->getTopScene() == menuScene.get();
}

void openMenu() {
    IClientInstance* currentClient = nullptr;
    {
        std::lock_guard lock(menuMutex);
        if (!client || !worldActive || menuScene) {
            return;
        }
        currentClient = client;
    }

    auto scene = currentClient->getSceneFactory().createCommonDialogInfoScreen("Better First Person", "");
    if (!scene) {
        FirstPersonBodyMod::getInstance().getSelf().getLogger().error("Failed to create the camera settings screen.");
        return;
    }

    {
        std::lock_guard lock(menuMutex);
        if (client != currentClient || !worldActive || menuScene) {
            return;
        }
        menuScene = scene;
        menuOpen = true;
        menuClosing = false;
        capturingKey = false;
        activeSlider = -1;
    }
    sceneStack(*currentClient)->pushScreen(scene, false);
}

void closeMenu() {
    IClientInstance* currentClient = nullptr;
    {
        std::lock_guard lock(menuMutex);
        if (!menuScene || menuClosing) {
            return;
        }

        persistCurrentSettings();
        capturingKey = false;
        activeSlider = -1;
        if (ownsTop() && client) {
            menuClosing = true;
            currentClient = client;
        }
    }

    if (currentClient != nullptr) {
        sceneStack(*currentClient)->schedulePopScreen(1);
    }
}

void clearMenu() {
    persistCurrentSettings();
    retiredScene = menuScene;
    menuScene.reset();
    client = nullptr;
    menuOpen = false;
    menuClosing = false;
    capturingKey = false;
    activeSlider = -1;
}

LL_TYPE_INSTANCE_HOOK(
    SettingsSceneRender,
    ll::memory::HookPriority::Normal,
    UIScene,
    &UIScene::$render,
    void,
    ScreenContext& context,
    FrameRenderObject const& object
) {
    struct RestoreView {
        ScreenView* previous;
        ~RestoreView() { menuRenderView = previous; }
    } restore{menuRenderView};
    {
        std::lock_guard lock(menuMutex);
        menuRenderView = menuScene.get() == this ? mScreenView.get() : nullptr;
    }
    origin(context, object);
}

LL_TYPE_INSTANCE_HOOK(
    SettingsSceneExit,
    ll::memory::HookPriority::Normal,
    UIScene,
    &UIScene::$onScreenExit,
    void,
    bool isPopping,
    bool transitions,
    std::shared_ptr<AbstractScene> next
) {
    bool const isMenuScene = [&] {
        std::lock_guard lock(menuMutex);
        return menuScene.get() == this;
    }();
    origin(isPopping, isMenuScene ? false : transitions, std::move(next));
    if (isMenuScene && isPopping) {
        std::lock_guard lock(menuMutex);
        if (menuScene.get() == this) {
            clearMenu();
        }
    }
}

void trackClient(ll::event::AfterUIRenderEvent& event) {
    bool shouldClose = false;
    {
        std::lock_guard lock(menuMutex);
        retiredScene.reset();
        auto& current = event.uiRenderContext().mClient;
        if (!menuScene || client == &current) {
            client = &current;
        }
        worldActive = current.getLocalPlayer() != nullptr;
        shouldClose = menuScene && !worldActive && ownsTop();
    }
    if (shouldClose) {
        closeMenu();
    }
}

void render(ll::event::BeforeUIRenderEvent& event) {
    std::lock_guard lock(menuMutex);
    if (!menuOpen || !menuScene || !client || !ownsTop() || menuRenderView != &event.screenView()) {
        return;
    }

    auto& context = event.uiRenderContext();
    if (&context.mClient != client || !context.mClient.getLocalPlayer()) {
        return;
    }

    auto& view = event.screenView();
    auto const pointer = view.mPointerLocationPrevious.get();
    screenWidth = view.mSize.get().x;
    screenHeight = view.mSize.get().y;
    displayedInverseScale = context.mClient.getGuiData()->mInvGuiScale;
    if (!std::isfinite(displayedInverseScale) || displayedInverseScale <= 0.0F) {
        return;
    }
    if (activeSlider >= 0) {
        setSliderValue(activeSlider, pointer.x, false);
    }
    event.cancel();
    drawMenu(context, view);
}

bool handleMousePress(float x, float y) {
    Bounds const panel = menuBounds();
    Bounds const closeButton{panel.right - 42.0F, panel.right, panel.top, panel.top + 25.0F};
    if (closeButton.contains(x, y)) {
        return true;
    }

    if (collisionToggleBounds(panel).contains(x, y)) {
        persistCurrentSettings();
        auto& mod = FirstPersonBodyMod::getInstance();
        auto settings = mod.getSettings();
        settings.cameraCollision = !settings.cameraCollision;
        mod.updateSettings(std::move(settings), true);
        return false;
    }

    Bounds const previousButton{panel.left + 15.0F, panel.left + 47.0F, panel.top + 32.0F, panel.top + 58.0F};
    Bounds const nextButton{panel.right - 47.0F, panel.right - 15.0F, panel.top + 32.0F, panel.top + 58.0F};
    if (previousButton.contains(x, y)) {
        selectedMode = (selectedMode + static_cast<int>(cameraModeCount) - 1) % static_cast<int>(cameraModeCount);
        return false;
    }
    if (nextButton.contains(x, y)) {
        selectedMode = (selectedMode + 1) % static_cast<int>(cameraModeCount);
        return false;
    }

    for (int row = 0; row < 3; ++row) {
        SliderGeometry const geometry = sliderGeometry(panel, row);
        Bounds const sliderBounds{
            geometry.trackLeft - 8.0F,
            geometry.trackRight + 8.0F,
            geometry.trackY - 12.0F,
            geometry.trackY + 12.0F
        };
        if (sliderBounds.contains(x, y)) {
            activeSlider = row;
            setSliderValue(row, x, false);
            return false;
        }
    }

    Bounds const keyButton{panel.left + 135.0F, panel.right - 14.0F, panel.top + 189.0F, panel.top + 214.0F};
    if (keyButton.contains(x, y)) {
        capturingKey = true;
    }
    return false;
}

void onMouse(ll::event::input::MouseInputEvent& event) {
    std::unique_lock lock(menuMutex);
    if (!menuOpen || !menuScene || !ownsTop()) {
        return;
    }

    auto const action = event.actionButtonId();
    if (action == MouseAction::ActionMove || action == MouseAction::ActionMoveRelative) {
        return;
    }
    if (event.buttonData() == MouseAction::DataUp) {
        if (action == MouseAction::ActionLeft && activeSlider >= 0) {
            activeSlider = -1;
            persistCurrentSettings();
        }
        return;
    }

    event.cancel();
    if (action == MouseAction::ActionLeft) {
        if (!std::isfinite(displayedInverseScale) || displayedInverseScale <= 0.0F) {
            return;
        }
        float const x = static_cast<float>(event.x()) * displayedInverseScale;
        float const y = static_cast<float>(event.y()) * displayedInverseScale;
        bool const shouldClose = handleMousePress(x, y);
        if (shouldClose) {
            lock.unlock();
            closeMenu();
        }
    }
}

void onKey(ll::event::input::KeyInputEvent& event) {
    std::unique_lock lock(menuMutex);
    auto& mod = FirstPersonBodyMod::getInstance();
    int key = event.keyCode();

    if (!event.isDown()) {
        if (key == heldToggleKey) {
            heldToggleKey = -1;
        }
        return;
    }

    auto settings = mod.getSettings();
    if (!menuOpen) {
        if (key != settings.menuKey || !worldActive || heldToggleKey == key) {
            return;
        }
        event.cancel();
        heldToggleKey = key;
        lock.unlock();
        openMenu();
        return;
    }

    if (!ownsTop()) {
        return;
    }

    if (capturingKey) {
        event.cancel();
        if (key == VK_ESCAPE) {
            capturingKey = false;
            return;
        }
        settings.menuKey = key;
        mod.updateSettings(std::move(settings), true);
        capturingKey = false;
        heldToggleKey = key;
        return;
    }

    if (key == settings.menuKey && heldToggleKey != key) {
        event.cancel();
        heldToggleKey = key;
        lock.unlock();
        closeMenu();
        return;
    }

    event.cancel();
    if (key == VK_ESCAPE) {
        lock.unlock();
        closeMenu();
    }
}

} // namespace

bool start() {
    if (listeners[0] && listeners[1] && listeners[2] && listeners[3]) {
        return true;
    }
    if (SettingsSceneRender::hook(true) != 0) {
        return false;
    }
    if (SettingsSceneExit::hook(true) != 0) {
        SettingsSceneRender::unhook(true);
        return false;
    }
    auto& bus = ll::event::EventBus::getInstance();
    listeners[0] = bus.emplaceListener<ll::event::AfterUIRenderEvent>(trackClient);
    listeners[1] = bus.emplaceListener<ll::event::BeforeUIRenderEvent>(render);
    listeners[2] = bus.emplaceListener<ll::event::input::KeyInputEvent>(onKey);
    listeners[3] = bus.emplaceListener<ll::event::input::MouseInputEvent>(onMouse);
    if (listeners[0] && listeners[1] && listeners[2] && listeners[3]) {
        return true;
    }
    stop();
    return false;
}

void stop() {
    IClientInstance* currentClient = nullptr;
    {
        std::lock_guard lock(menuMutex);
        auto& bus = ll::event::EventBus::getInstance();
        for (auto& listener : listeners) {
            if (listener) {
                bus.removeListener(listener);
                listener.reset();
            }
        }
        persistCurrentSettings();
        if (menuScene && ownsTop() && client) {
            currentClient = client;
        }
        retiredScene = menuScene;
        menuScene.reset();
        client = nullptr;
        menuOpen = false;
        menuClosing = false;
        capturingKey = false;
        worldActive = false;
        settingsDirty = false;
        activeSlider = -1;
        heldToggleKey = -1;
    }
    if (currentClient != nullptr) {
        sceneStack(*currentClient)->schedulePopScreen(1);
    }
    SettingsSceneExit::unhook(true);
    SettingsSceneRender::unhook(true);
}

} // namespace first_person_body::settings_menu
