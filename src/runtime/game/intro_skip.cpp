// Skip the intro ([game] skip_intro, on by default; --intro plays it for one run): from the start
// to PUSH START without the save notice, the rating text, the publisher's and developer's logos
// and the opening movie (about 70 s when watched, 20 s when every skippable part is skipped by
// hand, and the notice waits for a button).
//
// The game's TitleScene runs child scenes one after another: each one finishes with a result and
// a table (0x1213ce0) names the handler that queues the next. Analysis with the scene table, the
// timers and what was left alone: BOOT-SEQUENCE notes of 2026-12-25. Three hooks (hooks.txt):
//   - the notice scene's update: its "OK pressed" state from the start, so the dialog is never
//     made and the disc mount it waits for runs as always;
//   - the handler for "notice finished", which picks the first logo: the game's own handler for
//     "opening movie finished" in its place, which queues the title. The skipped scenes are never
//     queued, so nothing of theirs is loaded or needs freeing;
//   - TitleScene's enter: no fade in for the (now empty) notice scene.
// The attract loop (60 s idle at PUSH START) enters the logos through another handler and still
// plays them and the opening movie.
#include "ppu/ppu_recomp.h"
#include "runtime/config.h"
#include "runtime/log.h"

void f_0044e000(ppu::Ctx&);  // TitleScene: the opening movie finished; queues the title (r3 the TitleScene)

namespace ppu {
namespace {
bool skip() { return rt::cfg().skip_intro; }
}  // namespace

// Notice scene update (r3 the scene). State at +32: 0 show the dialog once faded in, 1 OK pressed:
// start the disc mount, 2 mounting, 3 mounted: finish.
void hook_intro_notice(Ctx& ctx, void (*orig)(Ctx&)) {
  const u32 scene = u32(ctx.r[3]);
  if (skip() && r32(scene + 32) == 0) w32(scene + 32, 1);
  orig(ctx);
}

// "Notice finished": the first logo's scene is queued here (r3 the TitleScene). The fade out
// (+60, seconds) would be of an empty screen.
void hook_intro_first_logo(Ctx& ctx, void (*orig)(Ctx&)) {
  if (!skip()) return orig(ctx);
  const u32 root = u32(ctx.r[3]);
  f_0044e000(ctx);
  wf32(root + 60, 0.0);
  LOG_I("game", "intro skipped: the title is next");
}

// TitleScene's enter queues the notice scene with a 1 s fade in (+64). Only together with the
// notice hook: without a fade in the scene is never told it is shown and would not show its dialog.
void hook_intro_enter(Ctx& ctx, void (*orig)(Ctx&)) {
  const u32 root = u32(ctx.r[3]);
  orig(ctx);
  if (skip()) wf32(root + 64, 0.0);
}

}  // namespace ppu
