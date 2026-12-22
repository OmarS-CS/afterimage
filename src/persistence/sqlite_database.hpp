#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

namespace afterimage {

    class SqliteError final : public std::runtime_error {

    public:
        SqliteError(int code, std::string message);

        [[nodiscard]] int code() const noexcept;

    private:
        int code_;
    };

    class SqliteDatabase;
    class SqliteStatement;
    class SqliteTransaction;

    enum class SqliteOpenMode { OpenExisting, OpenOrCreate };

    class SqliteDatabase final {
    public:
        explicit SqliteDatabase(
            const std::filesystem::path& path, SqliteOpenMode mode = SqliteOpenMode::OpenOrCreate);

        ~SqliteDatabase();

        SqliteDatabase(const SqliteDatabase&) = delete;

        SqliteDatabase& operator=(const SqliteDatabase&) = delete;

        SqliteDatabase(SqliteDatabase&& other) noexcept;

        SqliteDatabase& operator=(SqliteDatabase&& other) noexcept;

        [[nodiscard]] static SqliteDatabase inMemory();

        void execute(std::string_view sql);

        [[nodiscard]] SqliteStatement prepare(std::string_view sql);

    private:
        void close() noexcept;

        sqlite3* database_ { nullptr };
    };

    class SqliteStatement final {
    public:
        ~SqliteStatement();

        SqliteStatement(const SqliteStatement&) = delete;

        SqliteStatement& operator=(const SqliteStatement&) = delete;

        SqliteStatement(SqliteStatement&& other) noexcept;

        SqliteStatement& operator=(SqliteStatement&& other) noexcept;

        void bindInt(int index, int value);

        void bindInt64(int index, std::int64_t value);

        void bindText(int index, std::string_view value);

        void bindBlob(int index, const std::uint8_t* data, std::size_t size);

        // Returns true when a row is available.
        // Returns false when execution is complete.
        [[nodiscard]] bool step();

        void reset();

        [[nodiscard]] int columnInt(int index) const noexcept;

        [[nodiscard]] std::int64_t columnInt64(int index) const noexcept;

        [[nodiscard]] std::string columnText(int index) const;

        [[nodiscard]] std::vector<std::uint8_t> columnBlob(int index) const;

        [[nodiscard]] bool columnIsNull(int index) const noexcept;

    private:
        explicit SqliteStatement(sqlite3_stmt* statement) noexcept;

        void finalize() noexcept;

        friend class SqliteDatabase;

        sqlite3_stmt* statement_ { nullptr };
    };

    class SqliteTransaction final {
    public:
        explicit SqliteTransaction(SqliteDatabase& database);

        ~SqliteTransaction() noexcept;

        SqliteTransaction(const SqliteTransaction&) = delete;

        SqliteTransaction& operator=(const SqliteTransaction&) = delete;

        SqliteTransaction(SqliteTransaction&&) = delete;

        SqliteTransaction& operator=(SqliteTransaction&&) = delete;

        void commit();
        void rollback();

    private:
        SqliteDatabase* database_;
        bool active_ { true };
    };

} // namespace afterimage
