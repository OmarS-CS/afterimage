#include "sqlite_database.hpp"
#include "core/collection.hpp"
#include "core/metadata_filter.hpp"
#include "core/metadata_normalization.hpp"
#include "core/photo_file_type.hpp"

#include <sqlite3.h>

#include <limits>
#include <memory>
#include <utility>

namespace afterimage {

    namespace {

        [[noreturn]] void throwSqliteError(sqlite3* database, int code, std::string_view context)
        {
            std::string message { context };
            message += ": ";

            if (database != nullptr) {
                message += sqlite3_errmsg(database);
            }
            else {
                message += sqlite3_errstr(code);
            }

            throw SqliteError { code, std::move(message) };
        }

        sqlite3* statementDatabase(sqlite3_stmt* statement) noexcept
        {
            return sqlite3_db_handle(statement);
        }

        std::string_view sqlText(sqlite3_value* value)
        {
            const auto* text = reinterpret_cast<const char*>(sqlite3_value_text(value));
            if (!text)
                throw std::bad_alloc { };
            return { text, static_cast<std::size_t>(sqlite3_value_bytes(value)) };
        }

        void canonicalUuid(sqlite3_context* context, int, sqlite3_value** args) noexcept
        {
            try {
                const auto text = sqlText(args[0]);
                const auto id = Uuid::parse(text);
                sqlite3_result_int(context, id && id->toString() == text);
            }
            catch (const std::bad_alloc&) {
                sqlite3_result_error_nomem(context);
            }
        }

        void collectionKey(sqlite3_context* context, int, sqlite3_value** args) noexcept
        {
            try {
                const auto text = sqlText(args[0]);
                const auto name = collectionNameV1(text);
                if (name.display == text)
                    sqlite3_result_text(context, name.key.data(), static_cast<int>(name.key.size()),
                        SQLITE_TRANSIENT);
            }
            catch (const std::invalid_argument&) {
                // Invalid names produce NULL so the schema rejects them.
            }
            catch (const std::bad_alloc&) {
                sqlite3_result_error_nomem(context);
            }
        }

        void metadataKey(sqlite3_context* context, int, sqlite3_value** args) noexcept
        {
            try {
                const auto key = metadataSearchKeyV1(
                    static_cast<MetadataField>(sqlite3_value_int(args[0])), sqlText(args[1]));
                if (key)
                    sqlite3_result_text(
                        context, key->data(), static_cast<int>(key->size()), SQLITE_TRANSIENT);
            }
            catch (const std::bad_alloc&) {
                sqlite3_result_error_nomem(context);
            }
            catch (...) {
                sqlite3_result_error(context, "Could not normalize metadata search value", -1);
            }
        }

        void captureOrderKey(sqlite3_context* context, int, sqlite3_value** args) noexcept
        {
            if (sqlite3_value_type(args[0]) == SQLITE_NULL)
                return;
            try {
                const auto key = captureLocalOrderKeyV1(sqlText(args[0]));
                if (!key.empty())
                    sqlite3_result_text(
                        context, key.data(), static_cast<int>(key.size()), SQLITE_TRANSIENT);
            }
            catch (const std::bad_alloc&) {
                sqlite3_result_error_nomem(context);
            }
        }

        void sourceKind(sqlite3_context* context, int, sqlite3_value** args) noexcept
        {
            try {
                const auto type = classifyPhotoFile(std::filesystem::u8path(sqlText(args[0])));
                sqlite3_result_int(context,
                    type == PhotoFileType::Raw        ? 1
                        : type == PhotoFileType::Jpeg ? 2
                                                      : 0);
            }
            catch (const std::bad_alloc&) {
                sqlite3_result_error_nomem(context);
            }
            catch (...) {
                sqlite3_result_error(context, "Could not classify catalog asset path", -1);
            }
        }

        void registerDescriptiveTokenizer(sqlite3* database)
        {
            sqlite3_stmt* raw = nullptr;
            const auto prepared
                = sqlite3_prepare_v2(database, "SELECT fts5(?1)", -1, &raw, nullptr);
            const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(
                raw, sqlite3_finalize);
            if (prepared != SQLITE_OK)
                throwSqliteError(database, prepared, "Could not locate SQLite FTS5");
            fts5_api* api = nullptr;
            const auto bound = sqlite3_bind_pointer(raw, 1, &api, "fts5_api_ptr", nullptr);
            if (bound != SQLITE_OK)
                throwSqliteError(database, bound, "Could not bind SQLite FTS5 API pointer");
            const auto result = sqlite3_step(raw);
            if (result != SQLITE_ROW || !api)
                throwSqliteError(database, result, "Could not obtain SQLite FTS5 API");

            fts5_tokenizer tokenizer { [](void* context, const char**, int arguments,
                                           Fts5Tokenizer** instance) {
                                          if (arguments != 0)
                                              return SQLITE_ERROR;
                                          *instance = static_cast<Fts5Tokenizer*>(context);
                                          return SQLITE_OK;
                                      },
                [](Fts5Tokenizer*) { },
                [](Fts5Tokenizer*, void* context, int, const char* text, int size,
                    int (*emit)(void*, int, const char*, int, int, int)) {
                    if (size <= 0)
                        return SQLITE_OK;
                    try {
                        // A column can contain several separately bounded values of one field.
                        if (size > 5 * 1024 * 1024)
                            return SQLITE_TOOBIG;
                        const auto normalized
                            = normalizedMetadataTextV1({ text, static_cast<std::size_t>(size) });
                        if (!normalized)
                            return SQLITE_OK;
                        for (const auto& token : descriptiveTokensV1(*normalized)) {
                            // V1 uses token positions only. A folded token can expand across bytes
                            // and no source substring offsets are exposed by Library search.
                            const auto code = emit(context, 0, normalized->data() + token.begin,
                                static_cast<int>(token.end - token.begin), 0, size);
                            if (code != SQLITE_OK)
                                return code;
                        }
                        return SQLITE_OK;
                    }
                    catch (const std::bad_alloc&) {
                        return SQLITE_NOMEM;
                    }
                    catch (...) {
                        return SQLITE_ERROR;
                    }
                } };
            static char statelessTokenizer;
            const auto code = api->xCreateTokenizer(
                api, "darkroom_descriptive_v1", &statelessTokenizer, &tokenizer, nullptr);
            if (code != SQLITE_OK)
                throwSqliteError(database, code, "Could not register descriptive search tokenizer");
        }

    } // namespace

    SqliteError::SqliteError(int code, std::string message)
        : std::runtime_error { std::move(message) }, code_ { code }
    {
    }

    int SqliteError::code() const noexcept { return code_; }

    SqliteDatabase::SqliteDatabase(const std::filesystem::path& path, SqliteOpenMode mode)
    {
        // Under C++17, u8string() gives us std::string.
        // sqlite3_open_v2() expects UTF-8 filenames.
        const std::string filename = path.u8string();

        sqlite3* database = nullptr;

        const int result = sqlite3_open_v2(filename.c_str(), &database,
            SQLITE_OPEN_READWRITE | (mode == SqliteOpenMode::OpenOrCreate ? SQLITE_OPEN_CREATE : 0),
            nullptr);

        // SQLite can return a handle on failure. Own it before constructing any error message.
        std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)> connection { database,
            sqlite3_close_v2 };
        if (result != SQLITE_OK) {
            throwSqliteError(database, result, "Failed to open SQLite database");
        }

        // Return detailed SQLite result codes.
        sqlite3_extended_result_codes(database, 1);

        // FTS5 registration prepares a statement and can encounter a concurrent catalog write.
        const auto timeout = sqlite3_busy_timeout(database, 5000);
        if (timeout != SQLITE_OK)
            throwSqliteError(database, timeout, "Failed to set SQLite lock wait");

        // Foreign keys are intentionally enabled for every
        // Afterimage database connection.
        //
        // SQLite does not guarantee that FK enforcement is
        // enabled by default.
        const int foreignKeyResult
            = sqlite3_db_config(database, SQLITE_DBCONFIG_ENABLE_FKEY, 1, nullptr);

        if (foreignKeyResult != SQLITE_OK) {

            throwSqliteError(database, foreignKeyResult, "Failed to enable SQLite foreign keys");
        }
        constexpr auto functionFlags = SQLITE_UTF8 | SQLITE_DETERMINISTIC | SQLITE_INNOCUOUS;
        const auto addFunction = [&](const char* name, int parameters,
                                     void (*function)(sqlite3_context*, int, sqlite3_value**)) {
            const auto code = sqlite3_create_function_v2(database, name, parameters, functionFlags,
                nullptr, function, nullptr, nullptr, nullptr);
            if (code != SQLITE_OK)
                throwSqliteError(database, code, "Could not register catalog function");
        };
        addFunction("darkroom_metadata_key_v1", 2, metadataKey);
        addFunction("darkroom_metadata_source_v1", 1, sourceKind);
        addFunction("darkroom_uuid_v1", 1, canonicalUuid);
        addFunction("darkroom_collection_key_v1", 1, collectionKey);
        addFunction("darkroom_capture_order_key_v1", 1, captureOrderKey);
        registerDescriptiveTokenizer(database);
        database_ = connection.release();
    }

    SqliteDatabase::~SqliteDatabase() { close(); }

    SqliteDatabase::SqliteDatabase(SqliteDatabase&& other) noexcept
        : database_ { std::exchange(other.database_, nullptr) }
    {
    }

    SqliteDatabase& SqliteDatabase::operator=(SqliteDatabase&& other) noexcept
    {
        if (this != &other) {

            close();

            database_ = std::exchange(other.database_, nullptr);
        }

        return *this;
    }

    SqliteDatabase SqliteDatabase::inMemory()
    {
        return SqliteDatabase { std::filesystem::path { ":memory:" } };
    }

    void SqliteDatabase::execute(std::string_view sql)
    {
        std::string sqlString { sql };

        char* errorMessage = nullptr;

        const int result
            = sqlite3_exec(database_, sqlString.c_str(), nullptr, nullptr, &errorMessage);
        const std::unique_ptr<char, decltype(&sqlite3_free)> error { errorMessage, sqlite3_free };

        if (result != SQLITE_OK) {

            std::string message = "SQLite execution failed";

            if (error) {
                message += ": ";
                message += error.get();
            }

            throw SqliteError { result, std::move(message) };
        }
    }

    SqliteStatement SqliteDatabase::prepare(std::string_view sql)
    {
        if (sql.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
            throw std::length_error("SQL statement is too large.");
        }

        sqlite3_stmt* statement = nullptr;

        const int result = sqlite3_prepare_v2(database_, sql.empty() ? "" : sql.data(),
            static_cast<int>(sql.size()), &statement, nullptr);

        if (result != SQLITE_OK) {
            throwSqliteError(database_, result, "Failed to prepare SQLite statement");
        }

        // SQLite accepts whitespace and comments but produces no executable statement.
        if (statement == nullptr) {
            throw std::invalid_argument("An executable SQL statement is required.");
        }

        return SqliteStatement { statement };
    }

    void SqliteDatabase::close() noexcept
    {
        if (database_ == nullptr) {
            return;
        }

        // close_v2 safely defers destruction if a statement
        // unexpectedly still exists.
        sqlite3_close_v2(database_);

        database_ = nullptr;
    }

    SqliteStatement::SqliteStatement(sqlite3_stmt* statement) noexcept
        : statement_ { statement } { }

    SqliteStatement::~SqliteStatement() { finalize(); }

    SqliteStatement::SqliteStatement(SqliteStatement&& other) noexcept
        : statement_ { std::exchange(other.statement_, nullptr) }
    {
    }

    SqliteStatement& SqliteStatement::operator=(SqliteStatement&& other) noexcept
    {
        if (this != &other) {

            finalize();

            statement_ = std::exchange(other.statement_, nullptr);
        }

        return *this;
    }

    void SqliteStatement::bindInt(int index, int value)
    {
        const int result = sqlite3_bind_int(statement_, index, value);

        if (result != SQLITE_OK) {
            throwSqliteError(
                statementDatabase(statement_), result, "Failed to bind SQLite integer");
        }
    }

    void SqliteStatement::bindInt64(int index, std::int64_t value)
    {
        const int result = sqlite3_bind_int64(statement_, index, value);

        if (result != SQLITE_OK) {
            throwSqliteError(statementDatabase(statement_), result, "Failed to bind SQLite int64");
        }
    }

    void SqliteStatement::bindText(int index, std::string_view value)
    {
        if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
            throw std::length_error("SQLite text value is too large.");
        }

        const int result = sqlite3_bind_text(statement_, index, value.empty() ? "" : value.data(),
            static_cast<int>(value.size()), SQLITE_TRANSIENT);

        if (result != SQLITE_OK) {
            throwSqliteError(statementDatabase(statement_), result, "Failed to bind SQLite text");
        }
    }

    void SqliteStatement::bindBlob(int index, const std::uint8_t* data, std::size_t size)
    {
        if (data == nullptr && size != 0) {
            throw std::invalid_argument("A non-empty SQLite blob requires data.");
        }

        if (size > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
            throw std::length_error("SQLite blob is too large.");
        }

        // A null pointer passed to sqlite3_bind_blob would bind SQL NULL.
        const int result = size == 0
            ? sqlite3_bind_zeroblob(statement_, index, 0)
            : sqlite3_bind_blob(statement_, index, data, static_cast<int>(size), SQLITE_TRANSIENT);

        if (result != SQLITE_OK) {
            throwSqliteError(statementDatabase(statement_), result, "Failed to bind SQLite blob");
        }
    }

    bool SqliteStatement::step()
    {
        const int result = sqlite3_step(statement_);

        if (result == SQLITE_ROW) {
            return true;
        }

        if (result == SQLITE_DONE) {
            return false;
        }

        throwSqliteError(
            statementDatabase(statement_), result, "Failed to execute SQLite statement");
    }

    void SqliteStatement::reset()
    {
        const int result = sqlite3_reset(statement_);

        if (result != SQLITE_OK) {
            throwSqliteError(
                statementDatabase(statement_), result, "Failed to reset SQLite statement");
        }

        const int clearResult = sqlite3_clear_bindings(statement_);

        if (clearResult != SQLITE_OK) {
            throwSqliteError(
                statementDatabase(statement_), clearResult, "Failed to clear SQLite bindings");
        }
    }

    int SqliteStatement::columnInt(int index) const noexcept
    {
        return sqlite3_column_int(statement_, index);
    }

    std::int64_t SqliteStatement::columnInt64(int index) const noexcept
    {
        return sqlite3_column_int64(statement_, index);
    }

    std::string SqliteStatement::columnText(int index) const
    {
        const auto* text = sqlite3_column_text(statement_, index);

        const int size = sqlite3_column_bytes(statement_, index);

        if (text == nullptr) {
            return { };
        }

        return std::string { reinterpret_cast<const char*>(text), static_cast<std::size_t>(size) };
    }

    std::vector<std::uint8_t> SqliteStatement::columnBlob(int index) const
    {
        const auto* data = static_cast<const std::uint8_t*>(sqlite3_column_blob(statement_, index));

        const int size = sqlite3_column_bytes(statement_, index);

        if (data == nullptr || size <= 0) {
            return { };
        }

        return std::vector<std::uint8_t> { data, data + size };
    }

    bool SqliteStatement::columnIsNull(int index) const noexcept
    {
        return sqlite3_column_type(statement_, index) == SQLITE_NULL;
    }

    void SqliteStatement::finalize() noexcept
    {
        if (statement_ == nullptr) {
            return;
        }

        sqlite3_finalize(statement_);

        statement_ = nullptr;
    }

    SqliteTransaction::SqliteTransaction(SqliteDatabase& database) : database_ { &database }
    {
        database_->execute("BEGIN IMMEDIATE;");
    }

    SqliteTransaction::~SqliteTransaction() noexcept
    {
        if (!active_) {
            return;
        }

        try {
            database_->execute("ROLLBACK;");
        }
        catch (...) {
            // Destructors must not throw.
        }
    }

    void SqliteTransaction::commit()
    {
        if (!active_) {
            throw std::logic_error("SQLite transaction is not active.");
        }

        database_->execute("COMMIT;");

        active_ = false;
    }

    void SqliteTransaction::rollback()
    {
        if (!active_) {
            throw std::logic_error("SQLite transaction is not active.");
        }

        database_->execute("ROLLBACK;");

        active_ = false;
    }

} // namespace afterimage
