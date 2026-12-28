/*
 * DiskSweep - what the Mac does for it.
 *
 * Copyright (C) 2026 Chris Turner
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#import <Cocoa/Cocoa.h>

#include "dsPlatform.h"

static NSURL * url_of(const char * path) {
    return [NSURL fileURLWithFileSystemRepresentation:path isDirectory:NO relativeToURL:nil];
}

bool ds_trash(const char * path, char * why, size_t len) {
    @autoreleasepool {
        NSError * error = nil;
        BOOL      good  = [[NSFileManager defaultManager] trashItemAtURL:url_of(path) resultingItemURL:nil error:&error];

        if (!good) {
            snprintf(why, len, "%s", (error != nil) ? [[error localizedDescription] UTF8String] : "the Trash refused it");
        }
        return good == YES;
    }
}

bool ds_app_for_id(const char * id, char * path, size_t len) {
    @autoreleasepool {
        NSURL * url = [[NSWorkspace sharedWorkspace] URLForApplicationWithBundleIdentifier:@(id)];

        snprintf(path, len, "%s", (url != nil) ? [url fileSystemRepresentation] : "");
        return url != nil;
    }
}

void ds_show_in_finder(const char * path) {
    [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[url_of(path)]];
}

void ds_open(const char * path) {
    [[NSWorkspace sharedWorkspace] openURL:url_of(path)];
}

void ds_copy_text(const char * text) {
    NSString * string = [[NSFileManager defaultManager] stringWithFileSystemRepresentation:text length:strlen(text)];

    [[NSPasteboard generalPasteboard] clearContents];
    [[NSPasteboard generalPasteboard] setString:string forType:NSPasteboardTypeString];
}

void ds_open_privacy_settings(void) {
    [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_AllFiles"]];
}

// Both wait for the click that asked to be over: they run an event loop of their own
void ds_choose_folder(const char * title, const char * button, void ( *done )(const char * path)) {
    NSString * message = @(title), * prompt = @(button);

    dispatch_async(dispatch_get_main_queue(), ^{
        NSOpenPanel * panel = [NSOpenPanel openPanel];

        panel.canChooseDirectories = YES;
        panel.canChooseFiles = NO;
        panel.canCreateDirectories = YES;
        panel.message = message;
        panel.prompt = prompt;

        if ([panel runModal] == NSModalResponseOK) {
            done([panel.URL fileSystemRepresentation]);
        }
    });
}

@interface DsMenuTarget : NSObject
@property (nonatomic) NSInteger chosen;
- (void)choose:(NSMenuItem *)item;
@end

@implementation DsMenuTarget
- (void)choose:(NSMenuItem *)item {
    self.chosen = item.tag;
}

@end

void ds_popup_menu(const char * const * items, int count, int current, void ( *done )(int item)) {
    NSMenu *       menu   = [[NSMenu alloc] initWithTitle:@""];
    DsMenuTarget * target = [[DsMenuTarget alloc] init];

    target.chosen = -1;

    for (int i = 0; i < count; i++) {
        NSMenuItem * item = [menu addItemWithTitle:@(items[i]) action:@selector(choose:) keyEquivalent:@""];

        item.target = target;
        item.tag    = i;
        item.state  = (i == current) ? NSControlStateValueOn : NSControlStateValueOff;
    }

    dispatch_async(dispatch_get_main_queue(), ^{
        [menu popUpMenuPositioningItem:nil atLocation:[NSEvent mouseLocation] inView:nil];

        if (target.chosen >= 0) {
            done((int)target.chosen);
        }
    });
}

void ds_plain_text(const char * name, char * out, size_t len) {
    bool plain = true;

    for (const char * p = name; plain && (*p != '\0'); p++) {
        plain = ((unsigned char)*p >= 0x20) && ((unsigned char)*p < 0x7F);
    }

    if (!plain) {
        @autoreleasepool {
            NSString * text  = [[NSFileManager defaultManager] stringWithFileSystemRepresentation:name length:strlen(name)];
            NSString * latin = [text stringByApplyingTransform:NSStringTransformToLatin reverse:NO] ?: text;
            NSString * bare  = [latin stringByApplyingTransform:NSStringTransformStripCombiningMarks reverse:NO] ?: latin;
            NSData *   ascii = [bare dataUsingEncoding:NSASCIIStringEncoding allowLossyConversion:YES];

            snprintf(out, len, "%.*s", (int)ascii.length, (const char *)ascii.bytes);
        }

        for (char * p = out; *p != '\0'; p++) {
            *p = ((unsigned char)*p < 0x20) ? '?' : *p;
        }
        return;
    }
    snprintf(out, len, "%s", name);
}

double ds_window_scale(void) {
    NSWindow * window = NSApp.mainWindow ?: NSApp.windows.firstObject;

    return (window != nil) ? window.backingScaleFactor : 2.0;
}
