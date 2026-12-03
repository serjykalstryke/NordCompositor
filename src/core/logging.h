// Copyright 2026 Reion Wong <reionwong@gmail.com>
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CUTEFISH_CORE_LOGGING_H_
#define CUTEFISH_CORE_LOGGING_H_

#include <string_view>

#include "base/logging.h"

namespace nord::core {

using LogCategory = base::LogCategory;

// Applies `rules` (base::logging::setRules syntax) to every category.
void setLoggingRules(std::string_view rules);

} // namespace cutefish::core

extern const nord::core::LogCategory cfWayland;
extern const nord::core::LogCategory cfSession;
extern const nord::core::LogCategory cfDrm;
extern const nord::core::LogCategory cfRender;
extern const nord::core::LogCategory cfScene;
extern const nord::core::LogCategory cfCompositor;
extern const nord::core::LogCategory cfInput;
extern const nord::core::LogCategory cfInputTransitions;
extern const nord::core::LogCategory cfCursorTransitions;

#endif // CUTEFISH_CORE_LOGGING_H_
