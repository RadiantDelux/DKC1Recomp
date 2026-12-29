#ifndef DKC1_ANDROID_BRIDGE_H
#define DKC1_ANDROID_BRIDGE_H

/* Calls into the app's Java activity (android/.../DKC1Activity.java). */

/* Opens the system document picker (Storage Access Framework,
 * ACTION_OPEN_DOCUMENT) for one ROM file and copies it into `dir`. Returns
 * the copy's path, malloc'd, or NULL when the player cancels. Blocks the
 * calling (SDL) thread until the picker closes. */
char *Dkc1AndroidPickFile(const char *dir);

/* Display-cutout insets of the window in pixels: left, top, right, bottom.
 * Returns 0 when unknown. */
int Dkc1AndroidSafeAreaInsets(float out[4]);

/* Folder holding the mods packaged in the APK (extracted at start), or
 * NULL. */
const char *Dkc1AndroidBundledDir(void);

#endif
