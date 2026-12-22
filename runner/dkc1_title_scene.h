#pragma once
/* The start menu's live backdrop: the real game, run hidden from a saved
 * power-on state: a random level with the enemies removed, where Donkey and
 * Diddy play their cast-stage routine from the end credits. Nothing it
 * does survives: Dkc1TitleSceneStop restores the
 * power-on state (WRAM, VRAM, APU and cartridge SRAM) before the player's
 * own game runs a single frame. See docs/DK64_MENUS.md. */

#include <stdbool.h>

/* Saves the power-on state and starts booting the scene. Call before the
 * first emulated frame. False when the state cannot be saved. */
bool Dkc1TitleSceneStart(unsigned seed);
/* Runs the scene: up to max_hidden_frames frames that are not shown
 * (booting, changing level), or one frame that is. Returns true when the
 * frame now in the PPU is a scene frame to present. */
bool Dkc1TitleSceneStep(int max_hidden_frames);
/* True once a scene frame has been shown. */
bool Dkc1TitleSceneLive(void);
/* True once after the scene is shown again following hidden frames (a new
 * level came up): the host's cue to drop the audio made while hidden. */
bool Dkc1TitleSceneTakeReshown(void);
/* Gain for the scene's audio: 1, falling to 0 over the last frames before
 * the scene moves to another level, so its music fades rather than cuts. */
float Dkc1TitleSceneAudioGain(void);
bool Dkc1TitleSceneActive(void);
/* Restores the power-on state and frees the scene. Safe to call twice. */
void Dkc1TitleSceneStop(void);
