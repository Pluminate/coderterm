#pragma once

// Controls how the shared chat UI adapts to host width and which right-pane tabs are enabled.
// Defaults match CoderTerm; IDE hosts (such as Pluminate) can disable tabs they provide natively
// (e.g. Terminal dock, editor file tabs) or hide the right pane altogether.
struct ChatLayoutOptions {
    int sidebarThresholdPx = 720;    // below this width, sessions switch from left sidebar to top tabs
    int paneThresholdPx = 900;       // minimum width to auto-open the right pane
    bool allowTerminalTab = true;    // false when host provides its own terminal dock
    bool allowFilePreviewTab = true; // false when host opens files in its own editor
    bool showRightPane = true;       // false to suppress the right pane entirely

    bool operator==(const ChatLayoutOptions &) const = default;
};
