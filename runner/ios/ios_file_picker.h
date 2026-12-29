#ifndef DKC1_IOS_FILE_PICKER_H
#define DKC1_IOS_FILE_PICKER_H

#ifdef __cplusplus
extern "C" {
#endif

/* Opens the system document browser (UIDocumentPickerViewController,
 * opening content types, as a copy) for one ROM file. The picked file is
 * moved into `documents` (the app's Documents folder when NULL) and its new
 * path returned, malloc'd; NULL when the player cancels. */
char *Dkc1IosPickFile(const char *documents);

#ifdef __cplusplus
}
#endif

#endif
