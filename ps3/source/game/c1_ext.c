/* c1_ext.c -- what upstream's extensions (src/ext, pc/gfx/gl.c) give the
 * game when it is built with CFLAGS_EXTENSIONS, without the editor.
 *
 * CellBandicoot -- Crash Bandicoot (wurlyfox/c1 decompilation) for PS3 homebrew.
 *
 * The game is built with CFLAGS_EXTENSIONS (as upstream's PC build is) for
 * its high frame rate support: ticks as doubles, the objects' and camera's
 * steps scaled by ticks_per_frame, the animations interpolated (hq). The
 * editor, the free camera and the hardware perspective of src/ext are not
 * built: their hooks are empty here. GLUpdate (c1_glue.c) sets fps_mode from
 * the Options and paces the frames as gl.c does.
 *
 * Compiled with the game's headers.
 */

#include "common.h"
#include "gool.h"
#include "ext/ext.h"

ext_config_t ext_config = {
    .fps_mode = 0,
    .target_fps = 30.5,
    .enable_textures = 1,
    .enable_gouraud = 1,
};

hq_context_t hq = { .i_death_cam_prev = -1 };   /* gl.c; -1: the first death computes its turn */
gool_object *hover_obj = 0;     /* ext.c: the editor's object under the mouse */

/* ext/cam.c: the free camera; the game's camera as it is */
void CamExApply(void) { }
void CamExRestore(void) { }

/* ext/disgool.c: only for the editor's object summaries */
char *GoolDisassemble(uint32_t ins, uint32_t pc)
{
    static char none[] = "";
    (void)ins; (void)pc;
    return none;
}

/* gl.c: only for soft.c's wall map view (show_wallmap, never on here) */
int GLCreateTexture(dim2 dim, uint8_t *buf) { (void)dim; (void)buf; return 0; }
void GLUpdateTexture(int texid, rect2 rect, uint8_t *buf) { (void)texid; (void)rect; (void)buf; }
