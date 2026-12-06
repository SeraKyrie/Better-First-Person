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
#include "mc/client/gui/FontRepository.h"
#include "mc/client/gui/GuiData.h"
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
#include <utility>

namespace first_person_body::settings_menu {
namespace {

constexpr float panelWidth = 470.0F;
constexpr float panelHeight = 240.0F;
constexpr float scrollContentHeight = 264.0F;
constexpr int menuRowCount = 7;

constexpr std::array<std::string_view, cameraModeCount> modeNames{
    "Default",
    "Looking Down",
    "Looking Up",
    "Crouching (Sneak)",
    "Swimming",
    "Gliding (Elytra)",
    "Drawing Bow",
    "Crossbow Held"
};

struct ProfileCategory {
    std::string_view name;
    std::array<int, 3> modeIndices;
    int count;
};

constexpr std::array<ProfileCategory, 4> profileCategories{{
    {"General", {0, -1, -1}, 1},
    {"View Angle", {1, 2, -1}, 2},
    {"Movement", {3, 4, 5}, 3},
    {"Item Use", {6, 7, -1}, 2}
}};

struct Bounds {
    float left;
    float right;
    float top;
    float bottom;

    [[nodiscard]] bool contains(float x, float y) const {
        return x >= left && x <= right && y >= top && y <= bottom;
    }
};

struct Theme {
    mce::Color accent;
    mce::Color soft;
};

const std::array<Theme, 8> themes{{
    {{0.95F, 0.39F, 0.62F, 1.0F}, {0.32F, 0.12F, 0.23F, 1.0F}},
    {{0.31F, 0.62F, 0.96F, 1.0F}, {0.11F, 0.20F, 0.34F, 1.0F}},
    {{0.31F, 0.78F, 0.52F, 1.0F}, {0.10F, 0.27F, 0.18F, 1.0F}},
    {{0.69F, 0.45F, 0.94F, 1.0F}, {0.24F, 0.15F, 0.35F, 1.0F}},
    {{0.98F, 0.59F, 0.27F, 1.0F}, {0.35F, 0.21F, 0.11F, 1.0F}},
    {{0.94F, 0.32F, 0.37F, 1.0F}, {0.34F, 0.12F, 0.14F, 1.0F}},
    {{0.23F, 0.77F, 0.79F, 1.0F}, {0.10F, 0.27F, 0.28F, 1.0F}},
    {{0.68F, 0.71F, 0.76F, 1.0F}, {0.23F, 0.25F, 0.29F, 1.0F}}
}};

std::mutex menuMutex;
std::array<ll::event::ListenerPtr, 4> listeners;
IClientInstance* client = nullptr;
std::shared_ptr<AbstractScene> menuScene;
std::shared_ptr<AbstractScene> retiredScene;
bool menuOpen = false;
bool menuClosing = false;
bool capturingKey = false;
bool worldActive = false;
int selectedMode = 0;
int selectedCategory = 0;
int selectedProfileIndex = 0;
int selectedRow = 0;
int activeSlider = -1;
int heldToggleKey = -1;
float screenWidth = 0.0F;
float screenHeight = 0.0F;
float displayedInverseScale = 1.0F;
float cursorX = 0.0F;
float cursorY = 0.0F;
float scrollOffset = 0.0F;

std::string keyName(int keyCode) {
    if (keyCode < 0 || keyCode > 0xff) {
        return "Input " + std::to_string(keyCode);
    }

    UINT const scanCode = MapVirtualKeyA(static_cast<UINT>(keyCode), MAPVK_VK_TO_VSC);
    LONG keyData = static_cast<LONG>(scanCode << 16);
    if (keyCode == VK_LEFT || keyCode == VK_RIGHT || keyCode == VK_UP || keyCode == VK_DOWN
        || keyCode == VK_INSERT || keyCode == VK_DELETE || keyCode == VK_HOME || keyCode == VK_END
        || keyCode == VK_PRIOR || keyCode == VK_NEXT) {
        keyData |= 1L << 24;
    }

    std::array<char, 64> name{};
    int const length = GetKeyNameTextA(keyData, name.data(), static_cast<int>(name.size()));
    return length > 0 ? std::string(name.data(), static_cast<std::size_t>(length))
                      : "Key " + std::to_string(keyCode);
}

Font* menuFont(MinecraftUIRenderContext& context) {
    auto handle = context.mClient.getMinecraftGame_DEPRECATED().getFontRepository()->getFontFromFontType("smooth");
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
    mce::Color const& color,
    ui::TextAlignment alignment = ui::TextAlignment::Left
) {
    constexpr float lineHeight = 16.0F;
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

void fill(MinecraftUIRenderContext& context, Bounds const& bounds, mce::Color const& color, float opacity = 1.0F) {
    context.fillRectangle(RectangleArea{bounds.left, bounds.right, bounds.top, bounds.bottom}, color, opacity);
}

void outline(MinecraftUIRenderContext& context, Bounds const& bounds, mce::Color const& color, int thickness = 1) {
    context.drawRectangle(RectangleArea{bounds.left, bounds.right, bounds.top, bounds.bottom}, color, 1.0F, thickness);
}

Bounds menuBounds() {
    float const width = std::min(panelWidth, std::max(320.0F, screenWidth - 28.0F));
    float const height = std::min(panelHeight, std::max(220.0F, screenHeight - 28.0F));
    float const left = (screenWidth - width) * 0.5F;
    float const top = (screenHeight - height) * 0.5F;
    return {left, left + width, top, top + height};
}

Bounds mainColumnBounds(Bounds const& panel) {
    return {panel.left + 8.0F, panel.right - 96.0F, panel.top + 36.0F, panel.bottom - 5.0F};
}

Bounds accentSidebarBounds(Bounds const& panel) {
    return {panel.right - 88.0F, panel.right - 8.0F, panel.top + 36.0F, panel.bottom - 5.0F};
}

Bounds scrollViewport(Bounds const& panel) {
    return mainColumnBounds(panel);
}

float scrollY(Bounds const& panel, float contentY) {
    return panel.top + contentY - scrollOffset;
}

float maxScrollOffset(Bounds const& panel) {
    auto const viewport = scrollViewport(panel);
    return std::max(0.0F, scrollContentHeight - (viewport.bottom - viewport.top));
}

void clampScroll(Bounds const& panel) {
    scrollOffset = std::clamp(scrollOffset, 0.0F, maxScrollOffset(panel));
}

Bounds closeButtonBounds(Bounds const& panel) {
    return {panel.right - 34.0F, panel.right - 8.0F, panel.top + 5.0F, panel.top + 29.0F};
}

Bounds categoryBounds(Bounds const& panel) {
    auto const column = mainColumnBounds(panel);
    float const top = scrollY(panel, 56.0F);
    return {column.left + 2.0F, column.right - 10.0F, top, top + 25.0F};
}

Bounds categoryPreviousBounds(Bounds const& panel) {
    auto const column = mainColumnBounds(panel);
    float const top = scrollY(panel, 57.0F);
    return {column.left + 6.0F, column.left + 32.0F, top, top + 23.0F};
}

Bounds categoryNextBounds(Bounds const& panel) {
    auto const column = mainColumnBounds(panel);
    float const top = scrollY(panel, 57.0F);
    return {column.right - 32.0F, column.right - 6.0F, top, top + 23.0F};
}

Bounds profileBounds(Bounds const& panel) {
    auto const column = mainColumnBounds(panel);
    float const top = scrollY(panel, 84.0F);
    return {column.left + 2.0F, column.right - 10.0F, top, top + 25.0F};
}

Bounds profilePreviousBounds(Bounds const& panel) {
    auto const column = mainColumnBounds(panel);
    float const top = scrollY(panel, 85.0F);
    return {column.left + 6.0F, column.left + 32.0F, top, top + 23.0F};
}

Bounds profileNextBounds(Bounds const& panel) {
    auto const column = mainColumnBounds(panel);
    float const top = scrollY(panel, 85.0F);
    return {column.right - 32.0F, column.right - 6.0F, top, top + 23.0F};
}

Bounds offsetSliderBounds(Bounds const& panel, int index) {
    auto const column = mainColumnBounds(panel);
    float const top = scrollY(panel, 136.0F + static_cast<float>(index) * 38.0F);
    return {column.left + 2.0F, column.right - 10.0F, top, top + 33.0F};
}

Bounds offsetTrackBounds(Bounds const& panel, int index) {
    auto const card = offsetSliderBounds(panel, index);
    return {card.left + 12.0F, card.right - 12.0F, card.top + 24.0F, card.top + 27.0F};
}

Bounds accentChipBounds(Bounds const& panel, int index) {
    Bounds const sidebar = accentSidebarBounds(panel);
    constexpr float chipSize = 26.0F;
    constexpr float columnGap = 8.0F;
    float const gridWidth = chipSize * 2.0F + columnGap;
    float const gridLeft = sidebar.left + (sidebar.right - sidebar.left - gridWidth) * 0.5F;
    float const left = gridLeft + static_cast<float>(index % 2) * (chipSize + columnGap);
    float const top = sidebar.top + 28.0F + static_cast<float>(index / 2) * 40.0F;
    return {left, left + chipSize, top, top + chipSize};
}

Bounds keyBounds(Bounds const& panel) {
    auto const column = mainColumnBounds(panel);
    float const top = scrollY(panel, 273.0F);
    return {column.left + 2.0F, column.right - 10.0F, top, top + 27.0F};
}

Bounds keyCaptureBounds(Bounds const& panel) {
    auto const column = mainColumnBounds(panel);
    float const top = scrollY(panel, 275.0F);
    return {column.right - 151.0F, column.right - 18.0F, top, top + 23.0F};
}

Bounds rowBounds(Bounds const& panel, int row) {
    if (row == 0) {
        return categoryBounds(panel);
    }
    if (row == 1) {
        return profileBounds(panel);
    }
    if (row >= 2 && row <= 4) {
        return offsetSliderBounds(panel, row - 2);
    }
    if (row == 5) {
        return accentSidebarBounds(panel);
    }
    return keyBounds(panel);
}

void ensureSelectedRowVisible(Bounds const& panel) {
    Bounds const viewport = scrollViewport(panel);
    Bounds const selected = rowBounds(panel, selectedRow);
    if (selected.top < viewport.top) {
        scrollOffset -= viewport.top - selected.top;
    } else if (selected.bottom > viewport.bottom) {
        scrollOffset += selected.bottom - viewport.bottom;
    }
    clampScroll(panel);
}

void drawButton(
    MinecraftUIRenderContext& context,
    Font& font,
    Bounds const& bounds,
    std::string label,
    Theme const& theme,
    bool emphasized = false
) {
    bool const hovered = bounds.contains(cursorX, cursorY);
    fill(
        context,
        bounds,
        emphasized ? theme.soft : mce::Color{0.12F, 0.13F, 0.17F, 1.0F},
        hovered ? 1.0F : 0.94F
    );
    outline(context, bounds, emphasized || hovered ? theme.accent : mce::Color{0.25F, 0.26F, 0.30F, 1.0F});
    drawText(
        context,
        font,
        bounds.left + 5.0F,
        (bounds.top + bounds.bottom - 16.0F) * 0.5F,
        bounds.right - bounds.left - 10.0F,
        std::move(label),
        mce::Color{0.97F, 0.97F, 0.98F, 1.0F},
        ui::TextAlignment::Center
    );
}

void drawOffsetSlider(
    MinecraftUIRenderContext& context,
    Font& font,
    Bounds const& panel,
    Theme const& theme,
    int index,
    FirstPersonBodyConfig const& settings
) {
    static constexpr std::array<std::string_view, 3> labels{
        "Forward / back",
        "Left / right",
        "Down / up"
    };
    auto const card = offsetSliderBounds(panel, index);
    bool const selected = selectedRow == index + 2;
    fill(
        context,
        card,
        selected || card.contains(cursorX, cursorY) ? mce::Color{0.14F, 0.13F, 0.17F, 1.0F}
                                                    : mce::Color{0.09F, 0.09F, 0.12F, 1.0F}
    );
    outline(context, card, selected ? theme.accent : mce::Color{0.24F, 0.24F, 0.28F, 1.0F});

    auto const& position = settings.cameraPositions[static_cast<std::size_t>(selectedMode)];
    float const value = index == 0 ? position.forward : index == 1 ? position.left : position.vertical;
    float const fraction = std::clamp((value + 3.0F) / 6.0F, 0.0F, 1.0F);
    auto const track = offsetTrackBounds(panel, index);
    float const knobX = track.left + fraction * (track.right - track.left);
    drawText(
        context,
        font,
        card.left + 10.0F,
        card.top + 3.0F,
        190.0F,
        std::string(labels[static_cast<std::size_t>(index)]),
        mce::Color{0.96F, 0.96F, 0.98F, 1.0F}
    );
    drawText(
        context,
        font,
        card.right - 73.0F,
        card.top + 3.0F,
        60.0F,
        std::format("{:.2f}", value),
        theme.accent,
        ui::TextAlignment::Right
    );
    fill(context, track, mce::Color{0.22F, 0.22F, 0.26F, 1.0F});
    fill(context, {track.left, knobX, track.top, track.bottom}, theme.accent);
    fill(
        context,
        {knobX - 5.0F, knobX + 5.0F, track.top - 4.0F, track.bottom + 4.0F},
        mce::Color{0.98F, 0.98F, 1.0F, 1.0F}
    );
}

void drawScrollableContent(
    MinecraftUIRenderContext& context,
    Font& font,
    Bounds const& panel,
    Theme const& theme,
    FirstPersonBodyConfig const& settings
) {
    auto const white = mce::Color{0.96F, 0.96F, 0.98F, 1.0F};
    auto const surface = mce::Color{0.09F, 0.09F, 0.12F, 1.0F};
    auto const selectedSurface = mce::Color{0.14F, 0.13F, 0.17F, 1.0F};
    auto const column = mainColumnBounds(panel);

    drawText(context, font, column.left + 4.0F, scrollY(panel, 40.0F), 145.0F, "CAMERA PROFILE", theme.accent);
    Bounds const category = categoryBounds(panel);
    fill(
        context,
        category,
        selectedRow == 0 || category.contains(cursorX, cursorY) ? selectedSurface : surface
    );
    outline(context, category, selectedRow == 0 ? theme.accent : mce::Color{0.24F, 0.24F, 0.28F, 1.0F});
    drawButton(context, font, categoryPreviousBounds(panel), "<", theme, selectedRow == 0);
    drawButton(context, font, categoryNextBounds(panel), ">", theme, selectedRow == 0);
    drawText(
        context,
        font,
        category.left + 34.0F,
        category.top + 4.0F,
        category.right - category.left - 68.0F,
        "Category: " + std::string(profileCategories[static_cast<std::size_t>(selectedCategory)].name),
        white,
        ui::TextAlignment::Center
    );

    Bounds const profile = profileBounds(panel);
    fill(
        context,
        profile,
        selectedRow == 1 || profile.contains(cursorX, cursorY) ? selectedSurface : surface
    );
    outline(context, profile, selectedRow == 1 ? theme.accent : mce::Color{0.24F, 0.24F, 0.28F, 1.0F});
    drawButton(context, font, profilePreviousBounds(panel), "<", theme, selectedRow == 1);
    drawButton(context, font, profileNextBounds(panel), ">", theme, selectedRow == 1);
    drawText(
        context,
        font,
        profile.left + 32.0F,
        profile.top + 4.0F,
        profile.right - profile.left - 64.0F,
        "Profile: " + std::string(modeNames[static_cast<std::size_t>(selectedMode)]),
        white,
        ui::TextAlignment::Center
    );

    drawText(context, font, column.left + 4.0F, scrollY(panel, 118.0F), 160.0F, "CAMERA OFFSET", theme.accent);
    for (int index = 0; index < 3; ++index) {
        drawOffsetSlider(context, font, panel, theme, index, settings);
    }

    drawText(context, font, column.left + 4.0F, scrollY(panel, 256.0F), 100.0F, "OPTIONS", theme.accent);
    Bounds const key = keyBounds(panel);
    fill(
        context,
        key,
        capturingKey || selectedRow == 6 || key.contains(cursorX, cursorY) ? selectedSurface : surface
    );
    outline(context, key, capturingKey || selectedRow == 6 ? theme.accent : mce::Color{0.24F, 0.24F, 0.28F, 1.0F});
    drawText(context, font, key.left + 10.0F, key.top + 6.0F, 100.0F, "Menu key", white);
    drawButton(
        context,
        font,
        keyCaptureBounds(panel),
        capturingKey ? "Press a key..." : keyName(settings.menuKey),
        theme,
        capturingKey || selectedRow == 6
    );
}

void drawAccentSidebar(
    MinecraftUIRenderContext& context,
    Font& font,
    Bounds const& panel,
    Theme const& theme,
    FirstPersonBodyConfig const& settings
) {
    Bounds const sidebar = accentSidebarBounds(panel);
    auto const white = mce::Color{0.96F, 0.96F, 0.98F, 1.0F};
    fill(context, sidebar, mce::Color{0.09F, 0.09F, 0.12F, 1.0F});
    outline(
        context,
        sidebar,
        selectedRow == 5 ? theme.accent : mce::Color{0.24F, 0.24F, 0.28F, 1.0F}
    );
    drawText(
        context,
        font,
        sidebar.left + 3.0F,
        sidebar.top + 7.0F,
        sidebar.right - sidebar.left - 6.0F,
        "ACCENT",
        theme.accent,
        ui::TextAlignment::Center
    );
    for (std::size_t index = 0; index < themes.size(); ++index) {
        Bounds const chip = accentChipBounds(panel, static_cast<int>(index));
        fill(context, chip, themes[index].accent);
        bool const selected = static_cast<int>(index) == settings.uiThemeColor;
        outline(
            context,
            chip,
            selected || chip.contains(cursorX, cursorY) ? white : mce::Color{0.19F, 0.19F, 0.23F, 1.0F},
            selected ? 2 : 1
        );
    }
}

void drawScrollBar(MinecraftUIRenderContext& context, Bounds const& panel, Theme const& theme) {
    Bounds const viewport = scrollViewport(panel);
    Bounds const column = mainColumnBounds(panel);
    float const viewportHeight = viewport.bottom - viewport.top;
    if (scrollContentHeight <= viewportHeight) {
        return;
    }

    Bounds const track{column.right - 6.0F, column.right - 4.0F, viewport.top + 2.0F, viewport.bottom - 2.0F};
    fill(context, track, mce::Color{0.20F, 0.20F, 0.24F, 1.0F});
    float const thumbHeight = std::max(20.0F, (track.bottom - track.top) * viewportHeight / scrollContentHeight);
    float const thumbTravel = track.bottom - track.top - thumbHeight;
    float const fraction = maxScrollOffset(panel) > 0.0F ? scrollOffset / maxScrollOffset(panel) : 0.0F;
    float const thumbTop = track.top + thumbTravel * fraction;
    fill(context, {track.left, track.right, thumbTop, thumbTop + thumbHeight}, theme.accent);
}

void drawMenu(MinecraftUIRenderContext& context, ScreenView const& view) {
    glm::vec2 const size = view.mSize;
    screenWidth = size.x;
    screenHeight = size.y;
    Bounds const panel = menuBounds();
    Font* font = menuFont(context);
    if (font == nullptr) {
        return;
    }

    auto const settings = FirstPersonBodyMod::getInstance().getSettings();
    int const themeIndex = std::clamp(settings.uiThemeColor, 0, static_cast<int>(themes.size()) - 1);
    Theme const& theme = themes[static_cast<std::size_t>(themeIndex)];
    auto const black = mce::Color{0.01F, 0.01F, 0.02F, 1.0F};
    auto const frame = mce::Color{0.055F, 0.055F, 0.075F, 1.0F};
    auto const header = mce::Color{0.09F, 0.08F, 0.11F, 1.0F};

    clampScroll(panel);
    Bounds const column = mainColumnBounds(panel);
    Bounds const sidebar = accentSidebarBounds(panel);
    fill(context, {panel.left + 5.0F, panel.right + 5.0F, panel.top + 6.0F, panel.bottom + 6.0F}, black, 0.62F);
    fill(context, panel, frame);
    outline(context, panel, theme.accent, 2);
    fill(context, {panel.left + 2.0F, panel.right - 2.0F, panel.top + 2.0F, panel.top + 33.0F}, header);
    fill(context, {panel.left + 2.0F, panel.left + 5.0F, panel.top + 2.0F, panel.bottom - 2.0F}, theme.accent);
    fill(context, column, mce::Color{0.075F, 0.075F, 0.10F, 1.0F});
    outline(context, column, mce::Color{0.24F, 0.24F, 0.28F, 1.0F});
    fill(context, sidebar, mce::Color{0.075F, 0.075F, 0.10F, 1.0F});
    fill(context, {panel.left + 10.0F, panel.right - 10.0F, panel.top + 34.0F, panel.top + 36.0F}, theme.accent, 0.72F);
    drawText(
        context,
        *font,
        panel.left + 13.0F,
        panel.top + 9.0F,
        panelWidth - 70.0F,
        "Better First Person",
        mce::Color{0.98F, 0.98F, 1.0F, 1.0F}
    );
    context.flushImages(mce::Color{1.0F, 1.0F, 1.0F, 1.0F}, 1.0F, HashedString{"ui_fillColor"});
    context.flushText(0.0F, std::nullopt);

    auto const viewport = scrollViewport(panel);
    context.saveCurrentClippingRectangle();
    context.setClippingRectangle(RectangleArea{viewport.left, viewport.right, viewport.top, viewport.bottom});
    drawScrollableContent(context, *font, panel, theme, settings);
    context.flushImages(mce::Color{1.0F, 1.0F, 1.0F, 1.0F}, 1.0F, HashedString{"ui_fillColor"});
    context.flushText(0.0F, std::nullopt);
    context.restoreSavedClippingRectangle();

    drawAccentSidebar(context, *font, panel, theme, settings);
    drawScrollBar(context, panel, theme);
    Bounds const close = closeButtonBounds(panel);
    fill(
        context,
        close,
        close.contains(cursorX, cursorY) ? mce::Color{0.42F, 0.15F, 0.20F, 1.0F}
                                        : mce::Color{0.14F, 0.13F, 0.17F, 1.0F}
    );
    outline(context, close, close.contains(cursorX, cursorY) ? theme.accent : mce::Color{0.30F, 0.28F, 0.33F, 1.0F});
    drawText(
        context,
        *font,
        close.left,
        close.top + 4.0F,
        close.right - close.left,
        "X",
        mce::Color{0.98F, 0.98F, 1.0F, 1.0F},
        ui::TextAlignment::Center
    );
    context.flushImages(mce::Color{1.0F, 1.0F, 1.0F, 1.0F}, 1.0F, HashedString{"ui_fillColor"});
    context.flushText(0.0F, std::nullopt);
}

Bedrock::NotNullNonOwnerPtr<ISceneStack> sceneStack(IClientInstance& currentClient) {
    return currentClient.getSceneFactory().mUseClientInstanceStack ? currentClient.getClientSceneStack()
                                                                   : currentClient.getMainSceneStack();
}

bool ownsTop() {
    return client != nullptr && menuScene != nullptr && sceneStack(*client)->getTopScene() == menuScene.get();
}

bool isMenuView(ScreenView const& view) {
    if (!menuScene) {
        return false;
    }
    auto* const uiScene = static_cast<UIScene*>(menuScene.get());
    return uiScene->mScreenView.get() == &view;
}

void persistSettings() {
    auto& mod = FirstPersonBodyMod::getInstance();
    mod.updateSettings(mod.getSettings(), true);
}

void clearMenu() {
    if (menuOpen) {
        persistSettings();
    }
    retiredScene = menuScene;
    menuScene.reset();
    client = nullptr;
    menuOpen = false;
    menuClosing = false;
    capturingKey = false;
    activeSlider = -1;
    scrollOffset = 0.0F;
}

void closeMenu() {
    IClientInstance* currentClient = nullptr;
    {
        std::lock_guard lock(menuMutex);
        if (!menuScene || menuClosing) {
            return;
        }
        persistSettings();
        capturingKey = false;
        activeSlider = -1;
        if (client != nullptr) {
            menuClosing = true;
            currentClient = client;
        }
    }
    if (currentClient != nullptr) {
        sceneStack(*currentClient)->schedulePopScreen(1);
    }
}

void openMenu() {
    IClientInstance* currentClient = nullptr;
    {
        std::lock_guard lock(menuMutex);
        if (client == nullptr || !worldActive || menuScene != nullptr) {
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
        if (client != currentClient || !worldActive || menuScene != nullptr) {
            return;
        }
        selectedMode = std::clamp(selectedMode, 0, static_cast<int>(cameraModeCount) - 1);
        selectedRow = 0;
        activeSlider = -1;
        capturingKey = false;
        scrollOffset = 0.0F;
        menuScene = scene;
        menuOpen = true;
        menuClosing = false;
    }
    sceneStack(*currentClient)->pushScreen(scene, false);
}

LL_TYPE_INSTANCE_HOOK(
    FirstPersonBodySettingsSceneExit,
    ll::memory::HookPriority::Normal,
    UIScene,
    &UIScene::$onScreenExit,
    void,
    bool isPopping,
    bool doScreenTransitions,
    std::shared_ptr<AbstractScene> pushedScene
) {
    bool const isMenuScene = [&] {
        std::lock_guard lock(menuMutex);
        return menuScene.get() == this;
    }();
    origin(isPopping, isMenuScene ? false : doScreenTransitions, std::move(pushedScene));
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
        auto& currentClient = event.uiRenderContext().mClient;
        if (!menuScene || client == &currentClient) {
            client = &currentClient;
        }
        worldActive = currentClient.getLocalPlayer() != nullptr;
        if (menuScene && !ownsTop() && (menuClosing || !worldActive)) {
            clearMenu();
        }
        shouldClose = menuScene && !worldActive && ownsTop();
    }
    if (shouldClose) {
        closeMenu();
    }
}

void render(ll::event::BeforeUIRenderEvent& event) {
    std::lock_guard lock(menuMutex);
    if (!menuOpen || !menuScene || client == nullptr || !ownsTop() || !isMenuView(event.screenView())) {
        return;
    }

    auto& context = event.uiRenderContext();
    if (&context.mClient != client || context.mClient.getLocalPlayer() == nullptr) {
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
    cursorX = pointer.x;
    cursorY = pointer.y;
    if (activeSlider >= 0) {
        auto const viewport = scrollViewport(menuBounds());
        if (cursorY >= viewport.top && cursorY <= viewport.bottom) {
            auto const track = offsetTrackBounds(menuBounds(), activeSlider);
            float const fraction = std::clamp((cursorX - track.left) / (track.right - track.left), 0.0F, 1.0F);
            float const nextValue = std::round((-3.0F + fraction * 6.0F) * 20.0F) / 20.0F;
            auto settings = FirstPersonBodyMod::getInstance().getSettings();
            auto& position = settings.cameraPositions[static_cast<std::size_t>(selectedMode)];
            float* value = activeSlider == 0 ? &position.forward : activeSlider == 1 ? &position.left : &position.vertical;
            if (std::abs(*value - nextValue) >= 0.0001F) {
                *value = nextValue;
                FirstPersonBodyMod::getInstance().updateSettings(std::move(settings), false);
            }
        }
    }
    event.cancel();
    drawMenu(context, view);
}

void selectCategory(int direction) {
    int const categoryCount = static_cast<int>(profileCategories.size());
    selectedCategory = (selectedCategory + direction + categoryCount) % categoryCount;
    selectedProfileIndex = 0;
    selectedMode = profileCategories[static_cast<std::size_t>(selectedCategory)].modeIndices[0];
}

void selectProfile(int direction) {
    auto const& category = profileCategories[static_cast<std::size_t>(selectedCategory)];
    selectedProfileIndex = (selectedProfileIndex + direction + category.count) % category.count;
    selectedMode = category.modeIndices[static_cast<std::size_t>(selectedProfileIndex)];
}

void cycleTheme(int direction) {
    auto settings = FirstPersonBodyMod::getInstance().getSettings();
    int const count = static_cast<int>(themes.size());
    settings.uiThemeColor = (settings.uiThemeColor + direction + count) % count;
    FirstPersonBodyMod::getInstance().updateSettings(std::move(settings), false);
}

void beginKeyCapture() {
    capturingKey = true;
}

void adjustOffset(int axis, int direction) {
    auto settings = FirstPersonBodyMod::getInstance().getSettings();
    auto& position = settings.cameraPositions[static_cast<std::size_t>(selectedMode)];
    float* value = axis == 0 ? &position.forward : axis == 1 ? &position.left : &position.vertical;
    *value = std::clamp(*value + static_cast<float>(direction) * 0.05F, -3.0F, 3.0F);
    FirstPersonBodyMod::getInstance().updateSettings(std::move(settings), false);
}

void previewOffsetFromPointer(int slider, float x) {
    if (slider < 0 || slider >= 3) {
        return;
    }

    auto const track = offsetTrackBounds(menuBounds(), slider);
    float const fraction = std::clamp((x - track.left) / (track.right - track.left), 0.0F, 1.0F);
    float const nextValue = std::round((-3.0F + fraction * 6.0F) * 20.0F) / 20.0F;
    auto settings = FirstPersonBodyMod::getInstance().getSettings();
    auto& position = settings.cameraPositions[static_cast<std::size_t>(selectedMode)];
    float* value = slider == 0 ? &position.forward : slider == 1 ? &position.left : &position.vertical;
    if (std::abs(*value - nextValue) >= 0.0001F) {
        *value = nextValue;
        FirstPersonBodyMod::getInstance().updateSettings(std::move(settings), false);
    }
}

void activateSelectedRow() {
    switch (selectedRow) {
    case 0:
        selectCategory(1);
        break;
    case 1:
        selectProfile(1);
        break;
    case 5:
        cycleTheme(1);
        break;
    case 6:
        beginKeyCapture();
        break;
    default:
        break;
    }
}

void adjustSelectedRow(int direction) {
    if (selectedRow == 0) {
        selectCategory(direction);
    } else if (selectedRow == 1) {
        selectProfile(direction);
    } else if (selectedRow >= 2 && selectedRow <= 4) {
        adjustOffset(selectedRow - 2, direction);
    } else if (selectedRow == 5) {
        cycleTheme(direction);
    }
}

void onKey(ll::event::input::KeyInputEvent& event) {
    std::unique_lock lock(menuMutex);
    int const key = event.keyCode();
    if (!event.isDown()) {
        if (key == heldToggleKey) {
            heldToggleKey = -1;
        }
        return;
    }

    if (!menuOpen) {
        auto const settings = FirstPersonBodyMod::getInstance().getSettings();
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

    event.cancel();
    if (capturingKey) {
        if (key == VK_ESCAPE) {
            capturingKey = false;
            return;
        }
        if (key >= 0) {
            auto settings = FirstPersonBodyMod::getInstance().getSettings();
            settings.menuKey = key;
            FirstPersonBodyMod::getInstance().updateSettings(std::move(settings), false);
            capturingKey = false;
            heldToggleKey = key;
        }
        return;
    }

    auto const settings = FirstPersonBodyMod::getInstance().getSettings();
    if (key == settings.menuKey && heldToggleKey != key) {
        heldToggleKey = key;
        lock.unlock();
        closeMenu();
        return;
    }
    if (key == VK_ESCAPE) {
        lock.unlock();
        closeMenu();
        return;
    }

    if (key == VK_UP || key == VK_DOWN) {
        selectedRow = (selectedRow + (key == VK_UP ? menuRowCount - 1 : 1)) % menuRowCount;
        ensureSelectedRowVisible(menuBounds());
    } else if (key == VK_LEFT || key == VK_RIGHT) {
        adjustSelectedRow(key == VK_LEFT ? -1 : 1);
    } else if (key == VK_RETURN || key == VK_SPACE) {
        activateSelectedRow();
    }
}

bool handleContentMousePress(float x, float y, Bounds const& panel) {
    if (!scrollViewport(panel).contains(x, y)) {
        return false;
    }
    if (categoryPreviousBounds(panel).contains(x, y)) {
        selectedRow = 0;
        selectCategory(-1);
    } else if (categoryNextBounds(panel).contains(x, y)) {
        selectedRow = 0;
        selectCategory(1);
    } else if (categoryBounds(panel).contains(x, y)) {
        selectedRow = 0;
    } else if (profilePreviousBounds(panel).contains(x, y)) {
        selectedRow = 1;
        selectProfile(-1);
    } else if (profileNextBounds(panel).contains(x, y)) {
        selectedRow = 1;
        selectProfile(1);
    } else if (profileBounds(panel).contains(x, y)) {
        selectedRow = 1;
    } else {
        for (int index = 0; index < 3; ++index) {
            if (offsetSliderBounds(panel, index).contains(x, y)) {
                selectedRow = index + 2;
                activeSlider = index;
                previewOffsetFromPointer(index, x);
                return true;
            }
        }
        if (keyBounds(panel).contains(x, y)) {
            selectedRow = 6;
            beginKeyCapture();
        }
    }
    return true;
}

bool handleAccentMousePress(float x, float y, Bounds const& panel) {
    if (!accentSidebarBounds(panel).contains(x, y)) {
        return false;
    }

    selectedRow = 5;
    for (std::size_t index = 0; index < themes.size(); ++index) {
        if (accentChipBounds(panel, static_cast<int>(index)).contains(x, y)) {
            auto settings = FirstPersonBodyMod::getInstance().getSettings();
            settings.uiThemeColor = static_cast<int>(index);
            FirstPersonBodyMod::getInstance().updateSettings(std::move(settings), false);
            break;
        }
    }
    return true;
}

void onMouse(ll::event::input::MouseInputEvent& event) {
    std::unique_lock lock(menuMutex);
    if (!menuOpen || menuScene == nullptr || !ownsTop()) {
        return;
    }

    auto const action = event.actionButtonId();
    if (action == MouseAction::ActionMove || action == MouseAction::ActionMoveRelative) {
        return;
    }
    if (action == MouseAction::ActionWheel) {
        event.cancel();
        int const wheelDelta = event.buttonData();
        if (wheelDelta == 0) {
            return;
        }
        bool const scrollUp = wheelDelta > 0;
        scrollOffset += scrollUp ? -28.0F : 28.0F;
        clampScroll(menuBounds());
        return;
    }
    if (event.buttonData() == MouseAction::DataUp) {
        if (action == MouseAction::ActionLeft && activeSlider >= 0) {
            activeSlider = -1;
        }
        return;
    }

    event.cancel();
    if (action != MouseAction::ActionLeft || !std::isfinite(displayedInverseScale)
        || displayedInverseScale <= 0.0F) {
        return;
    }

    float const x = static_cast<float>(event.x()) * displayedInverseScale;
    float const y = static_cast<float>(event.y()) * displayedInverseScale;
    cursorX = x;
    cursorY = y;
    Bounds const panel = menuBounds();
    if (closeButtonBounds(panel).contains(x, y)) {
        lock.unlock();
        closeMenu();
        return;
    }
    if (handleAccentMousePress(x, y, panel)) {
        return;
    }
    handleContentMousePress(x, y, panel);
}

} // namespace

bool start() {
    if (listeners[0] && listeners[1] && listeners[2] && listeners[3]) {
        return true;
    }
    if (FirstPersonBodySettingsSceneExit::hook(true) != 0) {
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
        if (menuOpen) {
            persistSettings();
        }
        if (menuScene && ownsTop() && client != nullptr) {
            currentClient = client;
        }
        retiredScene = menuScene;
        menuScene.reset();
        client = nullptr;
        menuOpen = false;
        menuClosing = false;
        capturingKey = false;
        worldActive = false;
        activeSlider = -1;
        heldToggleKey = -1;
        scrollOffset = 0.0F;
    }
    if (currentClient != nullptr) {
        sceneStack(*currentClient)->schedulePopScreen(1);
    }
    FirstPersonBodySettingsSceneExit::unhook(true);
}

} // namespace first_person_body::settings_menu
