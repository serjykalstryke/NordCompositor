// Copyright 2026 Reion Wong <reionwong@gmail.com>
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "decoration/decoration_theme.h"
#include "ui/theme.h"

#include "render/renderer.h"
#include "render/rounded_shape.h"

#include <algorithm>

namespace nord::decoration {

namespace {

constexpr render::Color rgb(int r, int g, int b, float a = 1.0f)
{
    return render::Color {r / 255.0f, g / 255.0f, b / 255.0f, a};
}

const Palette kLight {
    rgb(255, 255, 255), // titleBar
    rgb(56, 56, 56), // captionActive   #383838
    rgb(127, 127, 127), // captionInactive #7F7F7F
    rgb(245, 246, 250), // opaqueBackdrop  #F5F6FA
};

const Palette kDark {
    rgb(44, 44, 45), // titleBar        #2C2C2D
    rgb(202, 203, 206), // captionActive   #CACBCE
    rgb(112, 112, 112), // captionInactive #707070
    rgb(44, 44, 45), // opaqueBackdrop  #2C2C2D
};

} // namespace

Metrics::Metrics()
    : cornerRadius(WindowVisualStyle().radius)
{
}

Theme::Theme() = default;

Theme::~Theme() = default;

void Theme::addObserver(ThemeObserver* observer)
{
    if (observer && std::find(m_observers.begin(), m_observers.end(), observer) == m_observers.end())
        m_observers.push_back(observer);
}

void Theme::removeObserver(ThemeObserver* observer)
{
    m_observers.erase(std::remove(m_observers.begin(), m_observers.end(), observer),
                      m_observers.end());
}

void Theme::setNordAppearance(const ui::Theme &theme)
{
    const auto color = [](const ui::Color &value) {
        return render::Color {
            value.r / 255.0f,
            value.g / 255.0f,
            value.b / 255.0f,
            value.a / 255.0f
        };
    };

    m_nordPalette = Palette {
        color(theme.secondBackground),
        color(theme.text),
        color(theme.disabledText),
        color(theme.background)
    };

    m_darkMode = theme.darkMode;
    m_reduceTransparency = theme.reduceTransparency;

    m_metrics.textPixelSize = std::clamp(
        base::roundToInt(theme.fontPointSize * 96.0 / 72.0),
        1, 128);

    render::setContinuousCorners(theme.continuousCorners);

    applyOpaqueBackdrop();
    clearTextures();
    notifyObservers();
}

void Theme::setDarkMode(bool dark)
{
    if (dark == m_darkMode)
        return;
    m_darkMode = dark;
    applyOpaqueBackdrop();
    clearTextures();
    notifyObservers();
}

void Theme::setReduceTransparency(bool reduce)
{
    if (reduce == m_reduceTransparency)
        return;
    m_reduceTransparency = reduce;
    applyOpaqueBackdrop();
    notifyObservers();
}

void Theme::applyOpaqueBackdrop()
{
    render::setOpaqueBackdrop(m_reduceTransparency ? std::optional(palette().opaqueBackdrop) : std::nullopt);
}

void Theme::setCaptionPointSize(double points)
{
    // Points to logical pixels at a fixed 96 dpi, as clients size text.
    const int pixels = std::clamp(base::roundToInt(points * 96.0 / 72.0), 1, 128);
    if (pixels == m_metrics.textPixelSize)
        return;
    m_metrics.textPixelSize = pixels;
    notifyObservers();
}

void Theme::setContinuousCorners(bool continuous)
{
    if (continuous == render::continuousCorners())
        return;
    render::setContinuousCorners(continuous);
    clearTextures();
    notifyObservers();
}

void Theme::setColoredWindowControls(bool colored)
{
    if (colored == m_coloredWindowControls)
        return;
    m_coloredWindowControls = colored;
    m_metrics.buttonSpacing = int(ui::window_controls::kSpacing);
    notifyObservers();
}

void Theme::setAccentColor(int index)
{
    if (index == m_accentColor)
        return;
    m_accentColor = index;
    notifyObservers();
}

void Theme::notifyObservers()
{
    // An observer may unregister while being notified.
    const auto observers = m_observers;
    for (ThemeObserver* observer : observers) {
        if (std::find(m_observers.begin(), m_observers.end(), observer) != m_observers.end())
            observer->onThemeChanged();
    }
}

const Palette& Theme::palette() const
{
    if (m_nordPalette)
        return *m_nordPalette;
    return m_darkMode ? kDark : kLight;
}

render::Color Theme::captionColor(bool active) const
{
    return active ? palette().captionActive : palette().captionInactive;
}

WindowVisualStyle Theme::visualStyle() const
{
    WindowVisualStyle style(m_darkMode, m_accentColor);

    if (m_nordPalette) {
        const auto accent = ui::Theme::current().highlight;

        style.snapPreviewFill.r = accent.r / 255.0f;
        style.snapPreviewFill.g = accent.g / 255.0f;
        style.snapPreviewFill.b = accent.b / 255.0f;
    }

    return style;
}

render::Texture* Theme::texture(render::Renderer& renderer, const std::string& key,
                                const std::function<ui::Bitmap()>& make)
{
    if (m_renderer != &renderer) {
        m_textures.clear();
        m_renderer = &renderer;
    }

    const auto existing = m_textures.find(key);
    if (existing != m_textures.end())
        return existing->second.get();

    const ui::Bitmap image = make();
    if (image.isNull())
        return nullptr;

    std::unique_ptr<render::Texture> texture = render::labelled(
        renderer.createTexture(image.size(), image.bits(), int(image.stride()),
                               image.format() == ui::Bitmap::Format::Rgba8888Premultiplied
                                       ? render::PixelFormat::Rgba8888
                                       : render::PixelFormat::Bgra8888),
        "decoration");
    render::Texture* result = texture.get();
    m_textures.emplace(key, std::move(texture));
    return result;
}

void Theme::clearTextures()
{
    m_textures.clear();
    m_renderer = nullptr;
}

} // namespace cutefish::decoration
