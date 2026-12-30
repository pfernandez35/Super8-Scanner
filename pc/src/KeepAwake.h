#pragma once

// Keeps the Mac and its display awake, and prevents macOS from slowing the application
// down in the background (App Nap). Closing the lid, the Sleep command or an empty
// battery still put the Mac to sleep. Released when destroyed.
class KeepAwake {
public:
    KeepAwake() = default;
    ~KeepAwake() { setActive(false); }
    KeepAwake(const KeepAwake&) = delete;
    KeepAwake& operator=(const KeepAwake&) = delete;

    void setActive(bool active);
    bool isActive() const { return m_activity != nullptr; }

private:
    void* m_activity = nullptr;   // NSProcessInfo activity, retained
};
