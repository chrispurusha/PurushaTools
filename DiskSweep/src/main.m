/*
 * DiskSweep - the application.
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

#include "dsDraw.h"
#include "dsModel.h"
#include "dsPlatform.h"
#include "prefs.h"
#include "synthlibPanelView.h"
#include "synthlibUpdate.h"

#define APP_NAME    "DiskSweep"

static const char *const kHelp =
    "Search: tick the disks and folders to look in, then press Search. Nothing is changed by searching.\n\n"
    "Duplicates: files and folders with exactly the same contents, whatever they are called, largest first. Click a row to see its copies, with two of them side by side below. Tick the ones to go; one copy always stays.\n\n"
    "Largest: what takes the most space. Click a folder to look inside it, or switch to Files for every large file in one list.\n\n"
    "Folders and Files, at the top of both, switch between the two.\n\n"
    "Duplicates are fine in: folders with copies you made on purpose, such as samples taken along from a large library. They are not listed as duplicates and cannot be ticked. Add one on the Search page, or with Fine here below a copy.\n\n"
    "Clean up: what applications and work have left behind, in lists to tick. Data goes to a holding area first, and can be put back. Caches and temporary work can be deleted at once.\n\n"
    "Nothing is ever deleted without asking you first.\n\n"
    "Remove moves what is ticked to the Trash, or deletes it at once if you choose that. Move puts it in a folder you choose. A duplicate is compared again with a copy that stays, just before it goes.\n\n"
    "\"My files only\" hides what is inside applications, Library folders and hidden folders. Those often hold copies on purpose: leave them unless you are sure.\n\n"
    "To let it see every folder, turn it on under Full Disk Access in System Settings, Privacy & Security.\n\n"
    "Everything it moved or deleted is written down: File, Show History.";

static NSString *const kRisk =
    @"DiskSweep can move and permanently delete files and folders. Deleting the wrong ones can lose your work, or stop applications or macOS from working.\n\n"
    "You use it at your own risk. It comes with no warranty of any kind, and its author is not responsible for any loss or damage.\n\n"
    "Before you remove anything:\n"
    "\u2022 have a backup that is up to date\n"
    "\u2022 be sure you know what each ticked item is\n"
    "\u2022 if in doubt, leave it";

@interface DsAppDelegate : NSObject<NSApplicationDelegate, NSMenuItemValidation>
@property (strong) NSWindow * window;
@property (strong) NSTimer *  ticker;
@end

@implementation DsAppDelegate

- (void)showHelp:(id)sender {
    (void)sender;
    synthlib_update_native_dialog(APP_NAME " " SYNTHLIB_VERSION_STRING, kHelp, "OK", NULL, NULL, NULL);
}

- (void)search:(id)sender {
    (void)sender;
    ds_start();
}

- (void)remove:(id)sender {
    (void)sender;
    ds_ask_remove();
}

- (void)move:(id)sender {
    (void)sender;
    ds_ask_move();
}

- (void)untick:(id)sender {
    (void)sender;
    ds_untick();
}

- (void)history:(id)sender {
    (void)sender;
    ds_open(ds_history_path());
}

- (void)access:(id)sender {
    (void)sender;
    ds_open_privacy_settings();
}

- (BOOL)validateMenuItem:(NSMenuItem *)item {
    if (item.action == @selector(history:)) {
        return [[NSFileManager defaultManager] fileExistsAtPath:@(ds_history_path())];
    }
    return (item.action != @selector(search:)) || (ds_busy() == eDsIdle);
}

// At every start, before there is anything to press
- (BOOL)acceptsRisk {
    NSAlert * alert = [[NSAlert alloc] init];

    alert.alertStyle                        = NSAlertStyleCritical;
    alert.messageText                       = @"Use DiskSweep at your own risk";
    alert.informativeText                   = kRisk;
    [alert addButtonWithTitle:@"I Understand"];
    [alert addButtonWithTitle:@"Quit"].keyEquivalent = @"\033";
    [NSApp activateIgnoringOtherApps:YES];
    return [alert runModal] == NSAlertFirstButtonReturn;
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;

    if (![self acceptsRisk]) {
        [NSApp terminate:nil];
        return;
    }
    synthlib_update_use_native_dialogs();
    ds_model_init();
    self.window                = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, DS_WINDOW_W, DS_WINDOW_H)
                                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable
                                             | NSWindowStyleMaskResizable)
                                  backing:NSBackingStoreBuffered
                                  defer:NO];
    self.window.title          = @APP_NAME;
    self.window.contentMinSize = NSMakeSize(1000.0, 560.0);
    self.window.contentView    = (__bridge_transfer NSView *)synthlib_panel_view_create(&gDsPanel, NULL, DS_WINDOW_W, DS_WINDOW_H);
    [self.window center];

    if (getenv("DISKSWEEP_SETTINGS") == NULL) {
        [self.window setFrameAutosaveName:@"DiskSweepWindow"];
    }
    [self.window makeKeyAndOrderFront:nil];
    self.ticker                = [NSTimer scheduledTimerWithTimeInterval:0.1 repeats:YES block:^(NSTimer * timer) {
                                      (void)timer;
                                      ds_model_tick();
                                  }];
    [NSApp activateIgnoringOtherApps:YES];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    (void)sender;
    return YES;
}

// Never in the middle of a move
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)sender {
    (void)sender;

    if ((ds_busy() == eDsActing) || (ds_busy() == eDsTidying)) {
        synthlib_update_native_dialog("Still working", "Files are being moved or deleted. Quit when that has finished, or press Stop first.", "OK", NULL, NULL, NULL);
        return NSTerminateCancel;
    }
    return NSTerminateNow;
}

@end

static NSMenu * add_menu(NSMenu * bar, NSString * title) {
    NSMenuItem * item = [[NSMenuItem alloc] init];
    NSMenu *     menu = [[NSMenu alloc] initWithTitle:title];

    item.submenu = menu;
    [bar addItem:item];
    return menu;
}

static void build_menu(void) {
    NSMenu * bar    = [[NSMenu alloc] init];
    NSMenu * app    = add_menu(bar, @"");
    NSMenu * file   = add_menu(bar, @"File");
    NSMenu * window = add_menu(bar, @"Window");

    [app addItemWithTitle:@"About " APP_NAME action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [app addItem:[NSMenuItem separatorItem]];
    [app addItemWithTitle:@"Hide " APP_NAME action:@selector(hide:) keyEquivalent:@"h"];
    [app addItemWithTitle:@"Quit " APP_NAME action:@selector(terminate:) keyEquivalent:@"q"];
    [file addItemWithTitle:@"Search" action:@selector(search:) keyEquivalent:@"r"];
    [file addItem:[NSMenuItem separatorItem]];
    [file addItemWithTitle:@"Move Ticked to a Folder..." action:@selector(move:) keyEquivalent:@""];
    [file addItemWithTitle:@"Remove Ticked..." action:@selector(remove:) keyEquivalent:@""];
    [file addItemWithTitle:@"Untick All" action:@selector(untick:) keyEquivalent:@""];
    [file addItem:[NSMenuItem separatorItem]];
    [file addItemWithTitle:@"Show History" action:@selector(history:) keyEquivalent:@""];
    [file addItemWithTitle:@"Full Disk Access Settings..." action:@selector(access:) keyEquivalent:@""];
    [window addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [window addItemWithTitle:@"Close" action:@selector(performClose:) keyEquivalent:@"w"];
    [add_menu(bar, @"Help") addItemWithTitle:@"How It Works" action:@selector(showHelp:) keyEquivalent:@"?"];
    NSApp.mainMenu = bar;
}

int main(void) {
    @autoreleasepool {
        DsAppDelegate * delegate = [[DsAppDelegate alloc] init];
        const char *    settings = getenv("DISKSWEEP_SETTINGS");       // tests keep theirs apart

        prefs_init((settings != NULL) ? settings : APP_NAME);
        [[NSApplication sharedApplication] setActivationPolicy:NSApplicationActivationPolicyRegular];
        build_menu();
        NSApp.delegate = delegate;
        [NSApp run];
    }
    return 0;
}
