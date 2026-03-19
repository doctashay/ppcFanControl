#import <Cocoa/Cocoa.h>

#include "ppcFanControlCore.h"
#include <string.h>

static NSString * const kPFCVersion = @"0.2.0";
static NSString * const kPresetSystem = @"System";
static NSString * const kPresetQuiet = @"Quiet";
static NSString * const kPresetBalanced = @"Balanced";
static NSString * const kPresetHighPerformance = @"High Performance";

static int preferredControlTarget(const pfc_control_t *control)
{
    if (!control) {
        return -1;
    }

    if (control->raw_found && control->raw_target_value >= 0) {
        return control->raw_target_value;
    }
    if (control->forced_target_value >= 0) {
        return control->forced_target_value;
    }
    return control->target_value;
}

@interface FanControlRow : NSObject
{
@public
    int controlID;
    int minValue;
    int maxValue;
    int rawCurrent;
    int rawTarget;
    BOOL explicitRange;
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
    NSPopUpButton *presetButton;
    NSTextField *statusLabel;
    NSString *lastError;
    NSInteger selectedPresetIndex;
}

- (void)buildUI;
- (NSArray *)fetchRows;
- (void)clearRows;
- (void)populateRows:(NSArray *)loadedRows;
- (NSTextField *)readOnlyLabelWithFrame:(NSRect)frame alignment:(NSTextAlignment)alignment;
- (void)applyResult:(const pfc_set_result_t *)result toRow:(FanControlRow *)row;
- (int)presetTargetForRow:(FanControlRow *)row presetIndex:(NSInteger)presetIndex;
- (void)presetChanged:(id)sender;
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
        selectedPresetIndex = 0;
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
        row->rawTarget = preferredControlTarget(control);
        row->explicitRange = control->range_explicit;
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
    y = [[window contentView] frame].size.height - 98.0f;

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
    int sliderValue;

    nameText = row->pumpControl
        ? [NSString stringWithFormat:@"%@ (pump)", row->location]
        : row->location;

    sliderValue = (row->rawTarget >= 0) ? row->rawTarget : row->rawCurrent;
    if (sliderValue < row->minValue) {
        sliderValue = row->minValue;
    }
    if (sliderValue > row->maxValue) {
        sliderValue = row->maxValue;
    }
    valueText = [NSString stringWithFormat:@"cur %d  tgt %d  min %d  max %d",
        row->rawCurrent, row->rawTarget, row->minValue, row->maxValue];

    [row->nameLabel setStringValue:nameText];
    [row->valueLabel setStringValue:valueText];
    [row->slider setMinValue:row->minValue];
    [row->slider setMaxValue:row->maxValue];
    [row->slider setIntValue:sliderValue];
}

- (void)applyResult:(const pfc_set_result_t *)result toRow:(FanControlRow *)row
{
    if (!result || !row) {
        return;
    }

    if (result->control.range_explicit || row->minValue < 0 || row->maxValue < row->minValue) {
        row->minValue = result->control.min_value;
        row->maxValue = result->control.max_value;
    }
    row->rawCurrent = result->control.raw_found ? result->control.raw_current_value : result->control.current_value;
    row->rawTarget = result->clamped;
    row->explicitRange = result->control.range_explicit;
    [self updateRowViews:row];
}

- (int)presetTargetForRow:(FanControlRow *)row presetIndex:(NSInteger)presetIndex
{
    if (!row) {
        return -1;
    }

    switch (presetIndex) {
    case 1:
        return row->minValue;
    case 2:
        return row->minValue + ((row->maxValue - row->minValue) / 2);
    case 3:
        return row->maxValue;
    default:
        return row->rawTarget >= 0 ? row->rawTarget : row->minValue;
    }
}

- (void)presetChanged:(id)sender
{
    NSEnumerator *enumerator;
    FanControlRow *row;
    NSInteger presetIndex;
    NSString *presetName;
    NSMutableArray *failedControls;

    presetIndex = [presetButton indexOfSelectedItem];
    if (presetIndex < 0) {
        [presetButton selectItemAtIndex:selectedPresetIndex];
        return;
    }

    presetName = [presetButton titleOfSelectedItem];
    failedControls = [NSMutableArray array];
    if (presetIndex == 0) {
        BOOL released = YES;

        [statusLabel setStringValue:@"Returning fan controls to the system thermal loop..."];
        enumerator = [rows objectEnumerator];
        while ((row = [enumerator nextObject]) != nil) {
            pfc_set_result_t result;
            char error_buffer[256];

            if (!pfc_release_control(row->controlID, 1, &result, error_buffer, sizeof(error_buffer))) {
                released = NO;
                break;
            }
        }

        if (!released) {
            char error_buffer[256];

            if (!pfc_release_all_control_loops(error_buffer, sizeof(error_buffer))) {
                [self setLastErrorMessage:[NSString stringWithFormat:@"ppcFanControl %@: %s", kPFCVersion, error_buffer]];
                [self updateStatus];
                [presetButton selectItemAtIndex:selectedPresetIndex];
                return;
            }
        }

        selectedPresetIndex = presetIndex;
        [presetButton selectItemAtIndex:selectedPresetIndex];
        [self setLastErrorMessage:nil];
        [self refreshRows:nil];
        return;
    }

    [statusLabel setStringValue:[NSString stringWithFormat:@"Applying %@ preset...", presetName]];
    enumerator = [rows objectEnumerator];
    while ((row = [enumerator nextObject]) != nil) {
        pfc_set_result_t result;
        char error_buffer[256];
        int target;

        if (row->pumpControl) {
            continue;
        }

        target = [self presetTargetForRow:row presetIndex:presetIndex];
        if (!pfc_set_control_target(row->controlID, target, row->pumpControl, &result, error_buffer, sizeof(error_buffer))) {
            [failedControls addObject:row->location];
            continue;
        }

        [self applyResult:&result toRow:row];
    }

    selectedPresetIndex = presetIndex;
    [presetButton selectItemAtIndex:selectedPresetIndex];
    if ([failedControls count] > 0) {
        [self setLastErrorMessage:[NSString stringWithFormat:@"ppcFanControl %@: preset skipped %@", kPFCVersion,
            [failedControls componentsJoinedByString:@", "]]];
    } else {
        [self setLastErrorMessage:nil];
    }
    [self updateStatus];
    (void) sender;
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

            if (latest->explicitRange || existing->minValue < 0 || existing->maxValue < existing->minValue) {
                existing->minValue = latest->minValue;
                existing->maxValue = latest->maxValue;
            }
            existing->rawCurrent = latest->rawCurrent;
            existing->rawTarget = latest->rawTarget;
            existing->explicitRange = latest->explicitRange;
            [self updateRowViews:existing];
        }
    }

    if (needsRebuild) {
        [self clearRows];
        [window setContentSize:NSMakeSize(760.0f, 138.0f + (CGFloat) [latestRows count] * 54.0f)];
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

    [statusLabel setStringValue:[NSString stringWithFormat:@"Setting %@ to %d...", row->location, [row->slider intValue]]];
    if (!pfc_set_control_target(row->controlID, [row->slider intValue], row->pumpControl, &result, error_buffer, sizeof(error_buffer))) {
        [self setLastErrorMessage:[NSString stringWithFormat:@"ppcFanControl %@: %s", kPFCVersion, error_buffer]];
        [self updateStatus];
        return;
    }

    [self setLastErrorMessage:nil];
    [self applyResult:&result toRow:row];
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
    NSTextField *presetLabel;

    loadedRows = [self fetchRows];
    frame = NSMakeRect(120.0f, 120.0f, 760.0f, 138.0f + (CGFloat) [loadedRows count] * 54.0f);
    window = [[NSWindow alloc] initWithContentRect:frame
        styleMask:(NSTitledWindowMask | NSClosableWindowMask | NSMiniaturizableWindowMask)
        backing:NSBackingStoreBuffered
        defer:NO];
    [window setTitle:@"ppcFanControl"];
    [window setDelegate:self];

    contentView = [window contentView];
    presetLabel = [self readOnlyLabelWithFrame:NSMakeRect(18.0f, frame.size.height - 42.0f, 80.0f, 20.0f)
        alignment:NSLeftTextAlignment];
    [presetLabel setStringValue:@"Preset"];
    [contentView addSubview:presetLabel];

    presetButton = [[[NSPopUpButton alloc] initWithFrame:NSMakeRect(86.0f, frame.size.height - 48.0f, 190.0f, 26.0f) pullsDown:NO] autorelease];
    [presetButton addItemWithTitle:kPresetSystem];
    [presetButton addItemWithTitle:kPresetQuiet];
    [presetButton addItemWithTitle:kPresetBalanced];
    [presetButton addItemWithTitle:kPresetHighPerformance];
    [presetButton selectItemAtIndex:selectedPresetIndex];
    [presetButton setTarget:self];
    [presetButton setAction:@selector(presetChanged:)];
    [contentView addSubview:presetButton];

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
