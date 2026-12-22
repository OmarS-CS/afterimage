#pragma once

class QWidget;

namespace afterimage {
    class LibrarySession;
}

namespace afterimage::frontend {
    void showImportRecovery(const LibrarySession& session, QWidget* parent);
}
