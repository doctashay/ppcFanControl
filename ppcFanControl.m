#import <Cocoa/Cocoa.h>

#include "ppcFanControlCore.h"
#include <string.h>

static NSString * const kPFCVersion = @"0.1.0";

@interface FanControlRow : NSObject
{
@public
    int controlID;
    int minValue;
    int maxValue;
    int rawCurrent;
    int rawTarget;
    BOOL pumpControl;
    NSString *location;
    NSSlider *slider;
    NSTextField *nameLabel;
    NSTextField *valueLabel;
}
@end

@implementation FanControlRow

- (void)dealloc
{
    [location release];
    [super dealloc];
}

@end

@interface AppController : NSObject
{
    NSWindow *window;
    NSMutableDictionary *rows;
    NSTextField *statusLabel;
    NSString *lastError;
}

- (void)buildUI;
- (NSArray *)fetchRows;
- (void)clearRows;
- (void)populateRows:(NSArray *)loadedRows;
- (NSTextField *)readOnlyLabelWithFrame:(NSRect)frame alignment:(NSTextAlignment)alignment;
- (void)updateRowViews:(FanControlRow *)row;
- (void)refreshRows:(id)sender;
- (void)sliderChanged:(id)sender;
- (void)applicationDidBecomeActive:(NSNotification *)notification;
- (void)setLastErrorMessage:(NSString *)message;
- (void)updateStatus;

@end

@implementation AppController

- (id)init
{
    self = [super init];
    if (self) {
        rows = [[NSMutableDictionary alloc] init];
    }
    return self;
}

- (void)dealloc
{
    [rows release];
    [lastError release];
    [super dealloc];
}

- (void)setLastErrorMessage:(NSString *)message
{
    if (lastError == message) {
        return;
    }

    [lastError release];
    lastError = [message copy];
}

- (void)updateStatus
{
    if (lastError) {
        [statusLabel setStringValue:lastError];
    } else {
        [statusLabel setStringValue:@""];
    }
}

- (void)clearRows
{
    NSEnumerator *enumerator;
    FanControlRow *row;

    enumerator = [rows objectEnumerator];
    while ((row = [enumerator nextObject]) != nil) {
        [row->nameLabel removeFromSuperview];
        [row->slider removeFromSuperview];
        [row->valueLabel removeFromSuperview];
    }

    [rows removeAllObjects];
}

- (NSTextField *)readOnlyLabelWithFrame:(NSRect)frame alignment:(NSTextAlignment)alignment
{
    NSTextField *label;

    label = [[[NSTextField alloc] initWithFrame:frame] autorelease];
    [label setBordered:NO];
    [label setDrawsBackground:NO];
    [label setEditable:NO];
    [label setSelectable:NO];
    [label setAlignment:alignment];
    return label;
}

- (NSArray *)fetchRows
{
    pfc_control_t *controls = NULL;
    size_t count = 0;
    char error_buffer[256];
    NSMutableArray *parsed;
    size_t i;

    parsed = [NSMutableArray array];
    if (!pfc_copy_controls(&controls, &count, error_buffer, sizeof(error_buffer))) {
        [self setLastErrorMessage:[NSString stringWithFormat:@"ppcFanControl %@: %s", kPFCVersion, error_buffer]];
        return parsed;
    }

    [self setLastErrorMessage:nil];
    for (i = 0; i < count; ++i) {
        pfc_control_t *control = &controls[i];
        FanControlRow *row;

        if (control->control_id < 0 || strstr(control->type, "fan") == NULL) {
            continue;
        }

        row = [[[FanControlRow alloc] init] autorelease];
        row->controlID = control->control_id;
        row->location = [[NSString stringWithUTF8String:control->location] copy];
        row->minValue = control->min_value;
        row->maxValue = control->max_value;
        row->rawCurrent = control->raw_found ? control->raw_current_value : control->current_value;
        row->rawTarget = control->raw_found ? control->raw_target_value : control->target_value;
        row->pumpControl = control->is_pump;
        [parsed addObject:row];
    }

    pfc_free_controls(controls);
    return parsed;
}

- (void)populateRows:(NSArray *)loadedRows
{
    NSView *contentView;
    CGFloat y;
    FanControlRow *row;

    contentView = [window contentView];
    y = [[window contentView] frame].size.height - 56.0f;

    for (row in loadedRows) {
        row->nameLabel = [self readOnlyLabelWithFrame:NSMakeRect(18.0f, y + 18.0f, 220.0f, 20.0f)
            alignment:NSLeftTextAlignment];
        [contentView addSubview:row->nameLabel];

        row->slider = [[[NSSlider alloc] initWithFrame:NSMakeRect(245.0f, y + 14.0f, 250.0f, 24.0f)] autorelease];
        [row->slider setTag:row->controlID];
        [row->slider setContinuous:NO];
        [row->slider setTarget:self];
        [row->slider setAction:@selector(sliderChanged:)];
        [contentView addSubview:row->slider];

        row->valueLabel = [self readOnlyLabelWithFrame:NSMakeRect(505.0f, y + 18.0f, 230.0f, 20.0f)
            alignment:NSRightTextAlignment];
        [contentView addSubview:row->valueLabel];

        [self updateRowViews:row];
        [rows setObject:row forKey:[NSNumber numberWithInt:row->controlID]];
        y -= 54.0f;
    }
}

- (void)updateRowViews:(FanControlRow *)row
{
    NSString *nameText;
    NSString *valueText;

    nameText = row->pumpControl
        ? [NSString stringWithFormat:@"%@ (pump)", row->location]
        : row->location;
    valueText = [NSString stringWithFormat:@"cur %d  tgt %d  min %d  max %d",
        row->rawCurrent, row->rawTarget, row->minValue, row->maxValue];

    [row->nameLabel setStringValue:nameText];
    [row->valueLabel setStringValue:valueText];
    [row->slider setMinValue:row->minValue];
    [row->slider setMaxValue:row->maxValue];
    [row->slider setIntValue:(row->rawTarget >= 0) ? row->rawTarget : row->minValue];
}

- (void)refreshRows:(id)sender
{
    NSArray *latestRows;
    FanControlRow *latest;
    BOOL needsRebuild;

    latestRows = [self fetchRows];
    needsRebuild = [latestRows count] != [rows count];

    if (!needsRebuild) {
        for (latest in latestRows) {
            FanControlRow *existing;

            existing = [rows objectForKey:[NSNumber numberWithInt:latest->controlID]];
            if (!existing) {
                needsRebuild = YES;
                break;
            }

            existing->minValue = latest->minValue;
            existing->maxValue = latest->maxValue;
            existing->rawCurrent = latest->rawCurrent;
            existing->rawTarget = latest->rawTarget;
            [self updateRowViews:existing];
        }
    }

    if (needsRebuild) {
        [self clearRows];
        [window setContentSize:NSMakeSize(760.0f, 96.0f + (CGFloat) [latestRows count] * 54.0f)];
        [self populateRows:latestRows];
    }

    [self updateStatus];
    (void) sender;
}

- (void)sliderChanged:(id)sender
{
    FanControlRow *row;
    pfc_set_result_t result;
    char error_buffer[256];

    row = [rows objectForKey:[NSNumber numberWithInt:[sender tag]]];
    if (!row) {
        return;
    }

    [statusLabel setStringValue:[NSString stringWithFormat:@"Setting %@ to %d rpm...", row->location, [row->slider intValue]]];
    if (!pfc_set_control_target(row->controlID, [row->slider intValue], row->pumpControl, &result, error_buffer, sizeof(error_buffer))) {
        [self setLastErrorMessage:[NSString stringWithFormat:@"ppcFanControl %@: %s", kPFCVersion, error_buffer]];
        [self updateStatus];
        return;
    }

    [self setLastErrorMessage:nil];
    row->minValue = result.control.min_value;
    row->maxValue = result.control.max_value;
    row->rawCurrent = result.control.raw_found ? result.control.raw_current_value : result.control.current_value;
    row->rawTarget = result.control.raw_found ? result.control.raw_target_value : result.control.target_value;
    [self updateRowViews:row];
    [self refreshRows:nil];
}

- (void)windowWillClose:(NSNotification *)notification
{
    [NSApp terminate:nil];
    (void) notification;
}

- (void)applicationDidBecomeActive:(NSNotification *)notification
{
    [self refreshRows:nil];
    (void) notification;
}

- (void)buildUI
{
    NSArray *loadedRows;
    NSRect frame;
    NSView *contentView;

    loadedRows = [self fetchRows];
    frame = NSMakeRect(120.0f, 120.0f, 760.0f, 96.0f + (CGFloat) [loadedRows count] * 54.0f);
    window = [[NSWindow alloc] initWithContentRect:frame
        styleMask:(NSTitledWindowMask | NSClosableWindowMask | NSMiniaturizableWindowMask)
        backing:NSBackingStoreBuffered
        defer:NO];
    [window setTitle:@"ppcFanControl"];
    [window setDelegate:self];

    contentView = [window contentView];
    [self populateRows:loadedRows];

    statusLabel = [[[NSTextField alloc] initWithFrame:NSMakeRect(18.0f, 20.0f, 717.0f, 20.0f)] autorelease];
    [statusLabel setBordered:NO];
    [statusLabel setDrawsBackground:NO];
    [statusLabel setEditable:NO];
    [statusLabel setSelectable:NO];
    [self updateStatus];
    [contentView addSubview:statusLabel];

    [window center];
    [window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [NSApp setDelegate:self];
}

@end

int main(int argc, char **argv)
{
    NSAutoreleasePool *pool;
    AppController *controller;

    pool = [[NSAutoreleasePool alloc] init];
    [NSApplication sharedApplication];
    [[NSProcessInfo processInfo] setProcessName:@"ppcFanControl"];

    (void) argc;
    (void) argv;
    controller = [[[AppController alloc] init] autorelease];
    [controller buildUI];

    [NSApp run];

    [pool release];
    return 0;
}
