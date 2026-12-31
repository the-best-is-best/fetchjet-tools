#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>
#include "session.h"

static browser::Session session;
static int result = 1;

// AppKit's run loop observes stop: after handling the next application event.
static void stopBrowser() {
    [NSApp stop:nil];
    [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined
        location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:0
        context:nil subtype:0 data1:0 data2:0] atStart:YES];
}

@interface Browser : NSObject <NSWindowDelegate, WKNavigationDelegate, NSTabViewDelegate>
@property(strong) NSWindow *window;
@property(strong) NSTabView *tabs;
@property(strong) NSButton *review;
@property(strong) NSMapTable<WKWebView *, NSString *> *offers;
@end

@implementation Browser
- (WKWebView *)current {
    return (WKWebView *)self.tabs.selectedTabViewItem.view;
}

- (void)refresh {
    NSString *url = [self.offers objectForKey:self.current];
    self.review.enabled = url != nil;
    self.review.title = url ?: @"—";
}

- (void)tabView:(NSTabView *)tabs didSelectTabViewItem:(NSTabViewItem *)item {
    [self refresh];
}

- (void)offer {
    NSString *url = [self.offers objectForKey:self.current];
    if (url) result = session.offer(url.UTF8String);
    stopBrowser();
}

- (void)add {
    if (self.tabs.numberOfTabViewItems >= 8) return;
    WKWebViewConfiguration *config = [WKWebViewConfiguration new];
    config.websiteDataStore = WKWebsiteDataStore.nonPersistentDataStore;
    config.defaultWebpagePreferences.allowsContentJavaScript = NO;
    WKWebView *view = [[WKWebView alloc] initWithFrame:NSZeroRect configuration:config];
    view.navigationDelegate = self;
    NSTabViewItem *tab = [[NSTabViewItem alloc] initWithIdentifier:nil];
    tab.view = view;
    tab.label = @"…";
    [self.tabs addTabViewItem:tab];
    [self.tabs selectTabViewItem:tab];
    NSString *initial = [NSString stringWithUTF8String:session.initial.c_str()];
    [view loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:initial]]];
}

- (void)remove {
    if (self.tabs.numberOfTabViewItems <= 1) {
        stopBrowser();
        return;
    }
    self.current.navigationDelegate = nil;
    [self.current stopLoading];
    [self.tabs removeTabViewItem:self.tabs.selectedTabViewItem];
}

- (void)back { [self.current goBack]; }
- (void)forward { [self.current goForward]; }
- (void)reload { [self.current reload]; }
- (void)windowWillClose:(NSNotification *)note { stopBrowser(); }

- (void)webView:(WKWebView *)view decidePolicyForNavigationAction:(WKNavigationAction *)action
    decisionHandler:(void (^)(WKNavigationActionPolicy))decide {
    NSString *url = action.request.URL.absoluteString;
    BOOL allowed = action.targetFrame.mainFrame && [action.request.HTTPMethod isEqualToString:@"GET"] &&
                   url && session.allows(url.UTF8String);
    [self.offers removeObjectForKey:view];
    [self refresh];
    decide(allowed ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel);
}

- (void)webView:(WKWebView *)view decidePolicyForNavigationResponse:(WKNavigationResponse *)response
    decisionHandler:(void (^)(WKNavigationResponsePolicy))decide {
    NSString *url = response.response.URL.absoluteString;
    if (!response.forMainFrame || !url || !session.allows(url.UTF8String) ||
        ![response.response isKindOfClass:NSHTTPURLResponse.class]) {
        decide(WKNavigationResponsePolicyCancel);
        return;
    }
    NSHTTPURLResponse *http = (NSHTTPURLResponse *)response.response;
    if (response.canShowMIMEType && ![http valueForHTTPHeaderField:@"Content-Disposition"]) {
        decide(WKNavigationResponsePolicyAllow);
        return;
    }
    decide(WKNavigationResponsePolicyCancel);
    if (http.statusCode == 200 && session.selectable(url.UTF8String)) {
        [self.offers setObject:url forKey:view];
        [self refresh];
#ifdef FJ_LOCAL_TEST
        if (self.current == view) [self offer];
#endif
    }
}

- (void)webView:(WKWebView *)view didFinishNavigation:(WKNavigation *)navigation {
    for (NSTabViewItem *item in self.tabs.tabViewItems)
        if (item.view == view) item.label = view.URL.absoluteString ?: @"…";
}

- (void)webView:(WKWebView *)view didReceiveAuthenticationChallenge:(NSURLAuthenticationChallenge *)challenge
    completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential *))complete {
    BOOL tls = [challenge.protectionSpace.authenticationMethod isEqualToString:NSURLAuthenticationMethodServerTrust];
    complete(tls ? NSURLSessionAuthChallengePerformDefaultHandling : NSURLSessionAuthChallengeCancelAuthenticationChallenge, nil);
}

- (void)run {
    self.offers = [NSMapTable weakToStrongObjectsMapTable];
    self.window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0,0,960,640)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    self.window.releasedWhenClosed = NO;
    self.window.delegate = self;
    self.window.title = @"FetchJet Browser";
    self.tabs = [[NSTabView alloc] initWithFrame:NSMakeRect(0,0,960,596)];
    self.tabs.delegate = self;
    self.tabs.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [self.window.contentView addSubview:self.tabs];
    NSArray *titles = @[@"←",@"→",@"↻",@"+",@"×",@"—"];
    SEL actions[] = {@selector(back),@selector(forward),@selector(reload),@selector(add),@selector(remove),@selector(offer)};
    for (NSUInteger i=0; i<titles.count; ++i) {
        NSButton *button = [NSButton buttonWithTitle:titles[i] target:self action:actions[i]];
        button.frame = NSMakeRect(8+i*48,602,i==5 ? 700 : 46,30);
        button.autoresizingMask = NSViewMinYMargin;
        if (i==5) {
            self.review = button;
            button.autoresizingMask |= NSViewWidthSizable;
        }
        [self.window.contentView addSubview:button];
    }
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    [NSTimer scheduledTimerWithTimeInterval:0.2 repeats:YES block:^(NSTimer *timer) {
        (void)timer;
        if (!session.alive()) stopBrowser();
    }];
    if (!session.ready()) return;
    [self add];
#ifdef FJ_LOCAL_TEST
    WKWebView *first = self.current;
    [self add];
    if (self.current == first || self.tabs.numberOfTabViewItems != 2) { result = 4; return; }
    NSRect frame = self.tabs.frame;
    self.rail.hovered = YES;
    [self layoutRail];
    if (!NSEqualRects(frame, self.tabs.frame) || self.closeButtons[1].hidden) { result = 7; return; }
    [self.selectButtons[0] performClick:nil];
    if (self.current != first) { result = 5; return; }
    [self.closeButtons[1] performClick:nil];
    self.rail.hovered = NO;
    [self.window makeFirstResponder:self.current];
    [self layoutRail];
    if (!self.closeButtons[0].hidden) { result = 8; return; }
    if (self.current != first || self.tabs.numberOfTabViewItems != 1) { result = 6; return; }
#endif
    [NSApp run];
}
@end

int main() {
    @autoreleasepool {
        if (!session.begin()) return 1;
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        Browser *browser = [Browser new];
        [browser run];
        return result;
    }
}
