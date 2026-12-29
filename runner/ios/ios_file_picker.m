/* The iOS ROM picker: the system document browser opened with the modern
 * UIDocumentPickerViewController API (iOS 14+, initForOpeningContentTypes:
 * asCopy:). The picked file arrives as a private copy, which is moved into
 * the app's Documents folder so later launches find it without asking.
 *
 * It runs before the SDL window exists, so it shows its own UIWindow and
 * spins the main run loop until the player picks or cancels (the same way
 * SDL's UIKit message boxes wait). */

#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "ios_file_picker.h"

#include <stdlib.h>
#include <string.h>

@interface Dkc1IosPickerDelegate : NSObject <UIDocumentPickerDelegate>
@property(nonatomic) BOOL done;
@property(nonatomic, strong) NSURL *picked;
@end

@implementation Dkc1IosPickerDelegate
- (void)documentPicker:(UIDocumentPickerViewController *)controller
    didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
  self.picked = urls.firstObject;
  self.done = YES;
}
- (void)documentPickerWasCancelled:(UIDocumentPickerViewController *)controller {
  self.done = YES;
}
@end

static NSArray<UTType *> *RomTypes(void) {
  NSMutableArray<UTType *> *types = [NSMutableArray array];
  for (NSString *ext in @[ @"sfc", @"smc" ]) {
    UTType *type = [UTType typeWithFilenameExtension:ext conformingToType:UTTypeData];
    if (type) [types addObject:type];
  }
  /* Files shared from other apps sometimes lose their extension: plain data
   * stays pickable, and the caller verifies the bytes anyway. */
  [types addObject:UTTypeData];
  return types;
}

/* Moves the picker's private copy into Documents under its own name,
 * replacing an older file of that name. */
static NSURL *KeepInDocuments(NSURL *copy, const char *documents) {
  NSFileManager *files = NSFileManager.defaultManager;
  NSString *dir = documents && *documents
                      ? [NSString stringWithUTF8String:documents]
                      : NSSearchPathForDirectoriesInDomains(NSDocumentDirectory,
                                                            NSUserDomainMask, YES).firstObject;
  NSURL *target = [[NSURL fileURLWithPath:dir isDirectory:YES]
      URLByAppendingPathComponent:copy.lastPathComponent];
  if ([target.path isEqualToString:copy.path]) return copy;
  [files removeItemAtURL:target error:nil];
  if ([files moveItemAtURL:copy toURL:target error:nil]) return target;
  if ([files copyItemAtURL:copy toURL:target error:nil]) return target;
  return copy;
}

char *Dkc1IosPickFile(const char *documents) {
  @autoreleasepool {
    UIWindow *window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];
    UIViewController *root = [[UIViewController alloc] init];
    root.view.backgroundColor = UIColor.blackColor;
    window.rootViewController = root;
    window.windowLevel = UIWindowLevelAlert;
    [window makeKeyAndVisible];

    UIDocumentPickerViewController *picker =
        [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:RomTypes()
                                                                    asCopy:YES];
    Dkc1IosPickerDelegate *delegate = [[Dkc1IosPickerDelegate alloc] init];
    picker.delegate = delegate;
    picker.allowsMultipleSelection = NO;
    picker.shouldShowFileExtensions = YES;
    picker.modalPresentationStyle = UIModalPresentationFormSheet;
    [root presentViewController:picker animated:YES completion:nil];

    while (!delegate.done) {
      [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
                               beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
    }

    char *result = NULL;
    if (delegate.picked) {
      NSURL *kept = KeepInDocuments(delegate.picked, documents);
      result = strdup(kept.fileSystemRepresentation);
    }
    window.hidden = YES;
    window.rootViewController = nil;
    return result;
  }
}
