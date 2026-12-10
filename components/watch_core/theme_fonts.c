// theme_fonts: the TrueType files the whole UI is drawn with, built into the
// firmware (EMBED_FILES in CMakeLists.txt). They must be in the app itself: a
// flash from flash.plonklab.com writes only the app.
//
// The PC preview (tools/face_preview) does not compile this file. It has its
// own theme_fonts_register(), which reads the same files from assets/fonts/.

#include <stdbool.h>

#include "face_engine.h"
#include "theme.h"

// The linker names an embedded file's first byte _binary_<file name>_start and
// the byte after its last one _binary_<file name>_end.
#define EMBEDDED(symbol) \
    extern const char symbol##_start[] asm("_binary_" #symbol "_start"); \
    extern const char symbol##_end[] asm("_binary_" #symbol "_end")

EMBEDDED(Jost_700_Bold_ttf);
EMBEDDED(Jost_600_Semi_ttf);
EMBEDDED(IBMPlexMono_Medium_ttf);

void theme_fonts_register(void)
{
    // The three families the theme and every face file may name. (A fourth,
    // "symbols", is LVGL's own icons and needs no file.)
    face_fonts_register("display", Jost_700_Bold_ttf_start,
                        (size_t)(Jost_700_Bold_ttf_end - Jost_700_Bold_ttf_start));
    face_fonts_register("label", Jost_600_Semi_ttf_start,
                        (size_t)(Jost_600_Semi_ttf_end - Jost_600_Semi_ttf_start));
    face_fonts_register("mono", IBMPlexMono_Medium_ttf_start,
                        (size_t)(IBMPlexMono_Medium_ttf_end - IBMPlexMono_Medium_ttf_start));
}
