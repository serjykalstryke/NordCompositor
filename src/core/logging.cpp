// Copyright 2026 Reion Wong <reionwong@gmail.com>
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "core/logging.h"

namespace nord::core {

void setLoggingRules(std::string_view rules)
{
    base::logging::setRules(rules);
}

} // namespace cutefish::core

const nord::core::LogCategory cfWayland("cutefish.wayland");
const nord::core::LogCategory cfSession("cutefish.session");
const nord::core::LogCategory cfDrm("cutefish.drm");
const nord::core::LogCategory cfRender("cutefish.render");
const nord::core::LogCategory cfScene("cutefish.scene");
const nord::core::LogCategory cfCompositor("cutefish.compositor");
const nord::core::LogCategory cfInput("cutefish.input");
const nord::core::LogCategory cfInputTransitions("cutefish.input.transitions");
const nord::core::LogCategory cfCursorTransitions("cutefish.cursor.transitions");
