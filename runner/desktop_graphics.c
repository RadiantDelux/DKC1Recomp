#include "desktop_graphics.h"
static int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
void Dkc1GraphicsDefault(Dkc1GraphicsSettings *s) {
  *s = (Dkc1GraphicsSettings){.reconstruct_mode=3, .strength=100,
      .softness=50, .shading=60, .window_scale=3, .aspect=2, .edge=3,
      .audio_enabled=1, .volume=100, .launcher=1,
      .partner_celebration_optin=0, .music_volume=100, .sfx_volume=100,
      .touch_opacity=80};
#if defined(DKC1_IOS) || defined(__ANDROID__)
  s->aspect = 3; /* phones start at 19.5:9 (the host's custom width) */
#endif
  Dkc1CrtSettingsDefault(&s->crt);
}
void Dkc1GraphicsClamp(Dkc1GraphicsSettings *s) {
  s->display=Clamp(s->display,0,kDkc1DisplayCount-1); s->upscaler=Clamp(s->upscaler,0,3);
  s->screen=Clamp(s->screen,0,3); s->reconstruct_mode=Clamp(s->reconstruct_mode,0,4);
  s->strength=Clamp(s->strength,0,100); s->softness=Clamp(s->softness,0,100);
  s->shading=Clamp(s->shading,0,100); Dkc1CrtSettingsClamp(&s->crt);
  s->window_scale=Clamp(s->window_scale,1,4); s->fullscreen=!!s->fullscreen;
  s->aspect=Clamp(s->aspect,0,3); /* 3: automatic width (kDkc1VideoAspectCustom) */ s->edge=Clamp(s->edge,0,3);
  s->audio_enabled=!!s->audio_enabled; s->volume=Clamp(s->volume,0,100);
  s->music_volume=Clamp(s->music_volume,0,100); s->sfx_volume=Clamp(s->sfx_volume,0,100);
  s->messages=Clamp(s->messages,0,2);
  s->touch_controls=Clamp(s->touch_controls,0,2);
  s->touch_opacity=Clamp(s->touch_opacity,20,100);
  s->state_slot=Clamp(s->state_slot,0,4);
  s->aquatic_fixes=Clamp(s->aquatic_fixes,0,1);
  s->launcher=!!s->launcher; s->partner_celebration_optin=!!s->partner_celebration_optin;
  s->graphics_api=Clamp(s->graphics_api,0,kDkc1ApiCount-1);
}
