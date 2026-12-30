#include "KeepAwake.h"

#import <Foundation/Foundation.h>

void KeepAwake::setActive(bool active) {
    if (active == isActive()) return;
    if (active) {
        // UserInitiated: no idle system sleep, no App Nap. LatencyCritical: precise timers
        const NSActivityOptions options = NSActivityUserInitiated | NSActivityLatencyCritical
                                          | NSActivityIdleDisplaySleepDisabled;
        id activity = [[NSProcessInfo processInfo] beginActivityWithOptions:options
                                                                     reason:@"Super 8 scan in progress"];
        m_activity = const_cast<void*>(CFBridgingRetain(activity));
    } else {
        id activity = CFBridgingRelease(m_activity);
        m_activity = nullptr;
        [[NSProcessInfo processInfo] endActivity:activity];
    }
}
