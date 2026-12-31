// The splash screen of the graphical menu
#include "menu_gfx.h"
#if FRENS_GFX_MENU
#include "splash_picture.h"
#include "repo_code.h"

void splashPage(MenuGfx::Splash &page)
{
    static const MenuGfx::Credit credits[] = {
        {"Based on", "MAME, Bryan McPhail"},
        {nullptr, "N. Salmoria, H. Shioya"},
        {"68000, Z80", "Karl Stenerud"},
        {nullptr, "J. Buchmueller, A. Holub"},
        {"YM2151, VLM5030", "J. Burczynski, E. Corvi"},
        {nullptr, "Tatsuyuki Satoh"},
        {"Pico port", "@frenskefrens"},
        {nullptr, "SolverTwins (5 games)"},
        {"HDMI driver", "fliperama86"},
        {"NES/WII controllers", "@PaintYourDragon"},
        {nullptr, "@adafruit"},
    };
    page.picture = &splashPicture;
    page.clip = &splashPictureClip;
    page.title = "Salamander";
    page.subtitle = "Seven Konami arcade games";
    page.credits = credits;
    page.creditCount = sizeof(credits) / sizeof(credits[0]);
    page.link = "github.com/PicoPlus-devel/pico-salamander";
    page.repo = &repoCode;
}
#endif
