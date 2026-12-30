#include "files_macos.h"

#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

namespace nj::launcher {
namespace {
std::string s_chosen;   // main thread only
bool s_open = false;
}

void choose_archive() {
  if (s_open) return;
  NSOpenPanel *p = [NSOpenPanel openPanel];
  p.canChooseFiles = YES;
  p.canChooseDirectories = NO;
  p.allowsMultipleSelection = NO;
  NSMutableArray<UTType *> *types = [NSMutableArray array];
  for (NSString *e in @[ @"rar", @"7z" ])
    if (UTType *t = [UTType typeWithFilenameExtension:e]) [types addObject:t];
  p.allowedContentTypes = types;
  p.directoryURL = [NSFileManager.defaultManager URLsForDirectory:NSDownloadsDirectory inDomains:NSUserDomainMask].firstObject;
  p.level = NSModalPanelWindowLevel;
  s_open = true;
  [p beginWithCompletionHandler:^(NSModalResponse r) {
    s_open = false;
    if (r == NSModalResponseOK && p.URL.path) s_chosen = p.URL.path.UTF8String;
  }];
}

bool archive_chosen(std::string &path) {
  if (s_chosen.empty()) return false;
  path.swap(s_chosen);
  s_chosen.clear();
  return true;
}

bool to_trash(const std::string &path) {
  return [NSFileManager.defaultManager trashItemAtURL:[NSURL fileURLWithPath:@(path.c_str())] resultingItemURL:nil error:nil];
}

}  // namespace nj::launcher
