#pragma once

#include <dwrite_3.h>

// DirectWrite's system font fallback, plus a last resort: a character it has no font for is drawn with an installed
// font that has it. Wine's fallback names fonts Proton doesn't ship (emoji map to "Noto Emoji" only), so without this
// those characters come out as boxes even when a font for them is installed.
IDWriteFontFallback* font_fallback();
