// Connects the terminal engine to CoderTerm. Compiled into the app and into the tests that show a TerminalView.
#include <QMenu>
#include <cstring>

#include "CoreBridge.h"
#include "MenuStyle.h"
#include "TerminalView.h"
#include "te_pty.h"

namespace {
QIcon menuIcon(const char *name, bool dark) {
    const auto is = [name](const char *n) { return std::strcmp(name, n) == 0; };
    const auto glyph = is("copy") ? MenuIcons::kCopy : is("paste") ? MenuIcons::kPaste
                     : is("selectAll") ? MenuIcons::kSelectAll : is("clear") ? MenuIcons::kClear
                     : is("splitRight") ? MenuIcons::kSplitRight : MenuIcons::kSplitDown;
    return MenuStyle::makeIcon(glyph, dark);
}

const bool connected = [] {
    te_set_term_program("CoderTerm");
    TerminalView::setHost({[](QMenu *menu, bool dark) { MenuStyle::apply(menu, dark); }, menuIcon,
                           CoreBridge::ptyAiRestoreCommand, CoreBridge::lastShellCommand, CoreBridge::suggestionHistory});
    return true;
}();
}
