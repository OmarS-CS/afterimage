#pragma once

#include "core/file_inspector.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>

namespace afterimage {

    // Ephemeral filesystem state. It is never stored in the catalog.
    struct MoveSourceState final {
        std::uint64_t volume;
        std::uint64_t file;
        std::uint64_t size;
        std::array<std::int64_t, 2> modified;
        std::array<std::int64_t, 2> changed;

        [[nodiscard]] bool sameFile(const MoveSourceState& other) const noexcept;
        [[nodiscard]] bool operator==(const MoveSourceState& other) const noexcept;
    };

    [[nodiscard]] std::optional<MoveSourceState> readMoveSourceState(
        const std::filesystem::path& path) noexcept;

    // Keeps the staged file's identity alive across publication and rollback.
    class ImportFilePin final {
    public:
        explicit ImportFilePin(const std::filesystem::path& path);
        ~ImportFilePin() noexcept;
        ImportFilePin(ImportFilePin&& other) noexcept;
        ImportFilePin(const ImportFilePin&) = delete;
        ImportFilePin& operator=(const ImportFilePin&) = delete;

        void recordPublication() noexcept;
        [[nodiscard]] bool matchesPublication(const std::filesystem::path& path) const noexcept;
        void rollbackPublication(
            std::filesystem::path& path, const std::filesystem::path& recovery) const noexcept;

    private:
        std::intptr_t handle_;
        std::optional<MoveSourceState> publication_;
    };

    // On failure, path identifies the retained source (or where to recover it).
    [[nodiscard]] bool cleanupMoveSource(std::filesystem::path& path,
        const std::filesystem::path& recovery, const std::optional<MoveSourceState>& original,
        const FileFingerprint& fingerprint, const FileInspector& inspector) noexcept;

} // namespace afterimage
