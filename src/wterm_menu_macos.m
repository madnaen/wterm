// Native macOS NSMenu bar for wterm
#import <Cocoa/Cocoa.h>

extern void wterm_action_new_window(void);
extern void wterm_action_new_tab(void);
extern void wterm_action_close_tab(void);
extern void wterm_action_prev_tab(void);
extern void wterm_action_next_tab(void);
extern void wterm_action_settings(void);
extern void wterm_action_copy(void);
extern void wterm_action_paste(void);
extern void wterm_action_clear(void);
extern void wterm_action_zoom_in(void);
extern void wterm_action_zoom_out(void);
extern void wterm_action_quit(void);

@interface WtermMenuTarget : NSObject
- (void)newWindow:(id)sender;
- (void)newTab:(id)sender;
- (void)closeTab:(id)sender;
- (void)prevTab:(id)sender;
- (void)nextTab:(id)sender;
- (void)openSettings:(id)sender;
- (void)copySel:(id)sender;
- (void)pasteSel:(id)sender;
- (void)clearScreen:(id)sender;
- (void)zoomIn:(id)sender;
- (void)zoomOut:(id)sender;
- (void)quitApp:(id)sender;
@end

@implementation WtermMenuTarget
- (void)newWindow:(id)sender { (void)sender; wterm_action_new_window(); }
- (void)newTab:(id)sender { (void)sender; wterm_action_new_tab(); }
- (void)closeTab:(id)sender { (void)sender; wterm_action_close_tab(); }
- (void)prevTab:(id)sender { (void)sender; wterm_action_prev_tab(); }
- (void)nextTab:(id)sender { (void)sender; wterm_action_next_tab(); }
- (void)openSettings:(id)sender { (void)sender; wterm_action_settings(); }
- (void)copySel:(id)sender { (void)sender; wterm_action_copy(); }
- (void)pasteSel:(id)sender { (void)sender; wterm_action_paste(); }
- (void)clearScreen:(id)sender { (void)sender; wterm_action_clear(); }
- (void)zoomIn:(id)sender { (void)sender; wterm_action_zoom_in(); }
- (void)zoomOut:(id)sender { (void)sender; wterm_action_zoom_out(); }
- (void)quitApp:(id)sender { (void)sender; wterm_action_quit(); }
@end

static WtermMenuTarget *g_target = nil;

static NSMenuItem *make_item(NSString *title, SEL action, NSString *key) {
    NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:key];
    [item setTarget:g_target];
    return item;
}

void wterm_setup_macos_menu(void) {
    if (!g_target) g_target = [[WtermMenuTarget alloc] init];
    NSMenu *menubar = [[NSMenu alloc] init];

    // App menu (wterm)
    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    NSMenu *appMenu = [[NSMenu alloc] initWithTitle:@"wterm"];
    [appMenu addItem:make_item(@"Settings…", @selector(openSettings:), @",")];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItem:make_item(@"Quit wterm", @selector(quitApp:), @"q")];
    [appItem setSubmenu:appMenu];
    [menubar addItem:appItem];

    // Shell menu
    NSMenuItem *shellItem = [[NSMenuItem alloc] init];
    NSMenu *shellMenu = [[NSMenu alloc] initWithTitle:@"Shell"];
    [shellMenu addItem:make_item(@"New Window", @selector(newWindow:), @"n")];
    [shellMenu addItem:make_item(@"New Tab", @selector(newTab:), @"t")];
    [shellMenu addItem:make_item(@"Close Tab", @selector(closeTab:), @"w")];
    [shellMenu addItem:[NSMenuItem separatorItem]];
    [shellMenu addItem:make_item(@"Previous Tab", @selector(prevTab:), @"{")];
    [shellMenu addItem:make_item(@"Next Tab", @selector(nextTab:), @"}")];
    [shellItem setSubmenu:shellMenu];
    [menubar addItem:shellItem];

    // Edit menu
    NSMenuItem *editItem = [[NSMenuItem alloc] init];
    NSMenu *editMenu = [[NSMenu alloc] initWithTitle:@"Edit"];
    [editMenu addItem:make_item(@"Copy", @selector(copySel:), @"c")];
    [editMenu addItem:make_item(@"Paste", @selector(pasteSel:), @"v")];
    [editMenu addItem:[NSMenuItem separatorItem]];
    [editMenu addItem:make_item(@"Clear", @selector(clearScreen:), @"k")];
    [editItem setSubmenu:editMenu];
    [menubar addItem:editItem];

    // View menu
    NSMenuItem *viewItem = [[NSMenuItem alloc] init];
    NSMenu *viewMenu = [[NSMenu alloc] initWithTitle:@"View"];
    [viewMenu addItem:make_item(@"Zoom In", @selector(zoomIn:), @"=")];
    [viewMenu addItem:make_item(@"Zoom Out", @selector(zoomOut:), @"-")];
    [viewItem setSubmenu:viewMenu];
    [menubar addItem:viewItem];

    [NSApp setMainMenu:menubar];
}
