#pragma once

#include <string>

namespace tbr {

/// A text box for a value that has a default. The default is in the box as real
/// text, so one letter of it can be changed (a gray hint would vanish at the
/// first key). `own` is the user's text, empty for the default: clearing the box
/// brings the default back when it is left. True when `own` changed.
bool prefilledText(const char* label, const std::string& automatic, std::string& own);

}  // namespace tbr
