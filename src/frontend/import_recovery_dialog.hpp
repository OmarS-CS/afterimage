#pragma once

class QWidget;

namespace darkroom {
    class LibrarySession;
}

namespace darkroom::frontend {
    void showImportRecovery(const LibrarySession& session, QWidget* parent);
}
