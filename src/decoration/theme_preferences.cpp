// Copyright 2026 Reion Wong <reionwong@gmail.com>
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "decoration/theme_preferences.h"
#include "core/main_loop.h"
#include "ui/nord_appearance.h"
#include "decoration/decoration_theme.h"
#include <filesystem>

namespace nord::decoration {

ThemePreferences::ThemePreferences(Theme &theme)
    : m_theme(theme)
{
    const auto path = ui::nordAppearancePath();

    std::error_code error;
    std::filesystem::create_directories(
        std::filesystem::path(path).parent_path(), error);

    if (!error) {
        m_watch = base::FileWatch::file(
            path, [this] { reload(); }, core::mainLoop());
    }

    reload();
}

void ThemePreferences::reload()
{
    const auto theme = ui::loadNordAppearance();
    ui::Theme::setCurrent(theme);
    m_theme.setNordAppearance(theme);
}

void ThemePreferences::reloadCaptionPointSize()
{
    reload();
}

void ThemePreferences::setCaptionPointSize(double points)
{
    if (points > 0)
        m_theme.setCaptionPointSize(points);
}

void ThemePreferences::setContinuousCorners(bool continuous)
{
    m_theme.setContinuousCorners(continuous);
}

void ThemePreferences::setReduceTransparency(bool reduce)
{
    m_theme.setReduceTransparency(reduce);
}

void ThemePreferences::setColoredWindowControls(bool colored)
{
    m_theme.setColoredWindowControls(colored);
}

void ThemePreferences::setAccentColor(int index)
{
    m_theme.setAccentColor(index);
}

void ThemePreferences::setDarkMode(bool dark)
{
    m_theme.setDarkMode(dark);
}

} // namespace cutefish::decoration
