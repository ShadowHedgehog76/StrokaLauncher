/* Icône du launcher dans la barre des menus de macOS (NSStatusItem) */
#import <Cocoa/Cocoa.h>

#include "tray.h"

static volatile int g_action;
static NSStatusItem *g_item;

@interface StrokaTrayTarget : NSObject
@end

@implementation StrokaTrayTarget
- (void)openStroka:(id)sender {
    (void)sender;
    g_action = TRAY_OPEN;
}
- (void)quitStroka:(id)sender {
    (void)sender;
    g_action = TRAY_QUIT;
}
/* App relancée depuis le Finder, le Launchpad ou Spotlight alors qu'elle tourne déjà : on rouvre la fenêtre */
- (void)reopen:(NSAppleEventDescriptor *)event withReplyEvent:(NSAppleEventDescriptor *)reply {
    (void)event;
    (void)reply;
    g_action = TRAY_OPEN;
}
@end

static StrokaTrayTarget *g_target;

int tray_init(const char *png, const char *tip) {
    @autoreleasepool {
        g_target = [[StrokaTrayTarget alloc] init];
        g_item = [[[NSStatusBar systemStatusBar] statusItemWithLength:NSSquareStatusItemLength] retain];
        if (!g_item) return -1;
        NSImage *img = png ? [[NSImage alloc] initWithContentsOfFile:[NSString stringWithUTF8String:png]] : nil;
        if (img) {
            [img setSize:NSMakeSize(18, 18)];
            g_item.button.image = img;
            [img release];
        } else {
            g_item.button.title = @"Stroka";
        }
        g_item.button.toolTip = [NSString stringWithUTF8String:tip ? tip : "Stroka"];

        NSMenu *menu = [[NSMenu alloc] initWithTitle:@"Stroka"];
        NSMenuItem *open = [[NSMenuItem alloc] initWithTitle:@"Ouvrir Stroka" action:@selector(openStroka:) keyEquivalent:@""];
        open.target = g_target;
        [menu addItem:open];
        [open release];
        [menu addItem:[NSMenuItem separatorItem]];
        NSMenuItem *quit = [[NSMenuItem alloc] initWithTitle:@"Fermer Stroka" action:@selector(quitStroka:) keyEquivalent:@""];
        quit.target = g_target;
        [menu addItem:quit];
        [quit release];
        g_item.menu = menu;
        [menu release];

        /* « rapp » (kAEReopenApplication) de la classe « aevt » (kCoreEventClass) */
        [[NSAppleEventManager sharedAppleEventManager] setEventHandler:g_target
                                                          andSelector:@selector(reopen:withReplyEvent:)
                                                        forEventClass:0x61657674
                                                           andEventID:0x72617070];
    }
    return 0;
}

int tray_poll(void) {
    int a = g_action;
    g_action = TRAY_NONE;
    return a;
}

void tray_app_hidden(int hidden) {
    @autoreleasepool {
        if (hidden) {
            /* plus d'icône dans le Dock ni dans Cmd+Tab : le launcher vit dans la barre des menus */
            [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        } else {
            [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
            [NSApp activateIgnoringOtherApps:YES];
        }
    }
}

void tray_shutdown(void) {
    if (!g_item) return;
    @autoreleasepool {
        [[NSStatusBar systemStatusBar] removeStatusItem:g_item];
        [g_item release];
        g_item = nil;
    }
}
