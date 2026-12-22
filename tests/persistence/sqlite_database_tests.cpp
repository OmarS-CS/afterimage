#include <gtest/gtest.h>

#include "core/uuid.hpp"
#include "persistence/sqlite_database.hpp"

#include <cstdint>
#include <chrono>
#include <filesystem>
#include <future>
#include <string>
#include <vector>

using namespace afterimage;

namespace {

    class TemporaryDatabasePath final {
    public:
        TemporaryDatabasePath()
        {
            path_ = std::filesystem::temp_directory_path()
                / ("afterimage-sqlite-" + Uuid::generate().toString() + ".db");
        }

        ~TemporaryDatabasePath()
        {
            std::error_code error;

            std::filesystem::remove(path_, error);

            std::filesystem::remove(path_.string() + "-journal", error);

            std::filesystem::remove(path_.string() + "-wal", error);

            std::filesystem::remove(path_.string() + "-shm", error);
        }

        [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

    private:
        std::filesystem::path path_;
    };

} // namespace

TEST(SqliteDatabaseTests, CanInsertAndReadValues)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    database.execute("CREATE TABLE example ("
                     "    id INTEGER PRIMARY KEY,"
                     "    name TEXT NOT NULL"
                     ");");

    auto insert = database.prepare("INSERT INTO example(id, name) "
                                   "VALUES(?1, ?2);");

    insert.bindInt64(1, 42);
    insert.bindText(2, "Afterimage");

    EXPECT_FALSE(insert.step());

    auto query = database.prepare("SELECT id, name "
                                  "FROM example;");

    ASSERT_TRUE(query.step());

    EXPECT_EQ(query.columnInt64(0), 42);

    EXPECT_EQ(query.columnText(1), "Afterimage");

    EXPECT_FALSE(query.step());
}

TEST(SqliteDatabaseTests, BlobRoundTripsExactly)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    database.execute("CREATE TABLE example ("
                     "    data BLOB NOT NULL"
                     ");");

    const std::vector<std::uint8_t> original { 0x00, 0x01, 0x7F, 0x80, 0xFE, 0xFF };

    auto insert = database.prepare("INSERT INTO example(data) "
                                   "VALUES(?1);");

    insert.bindBlob(1, original.data(), original.size());

    EXPECT_FALSE(insert.step());

    auto query = database.prepare("SELECT data FROM example;");

    ASSERT_TRUE(query.step());

    EXPECT_EQ(query.columnBlob(0), original);
}

TEST(SqliteDatabaseTests, ForeignKeysAreEnforced)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    database.execute("CREATE TABLE parent ("
                     "    id INTEGER PRIMARY KEY"
                     ");"

                     "CREATE TABLE child ("
                     "    parent_id INTEGER NOT NULL,"
                     "    FOREIGN KEY(parent_id) "
                     "        REFERENCES parent(id)"
                     ");");

    auto insert = database.prepare("INSERT INTO child(parent_id) "
                                   "VALUES(?1);");

    insert.bindInt(1, 999);

    EXPECT_THROW(static_cast<void>(insert.step()), SqliteError);
}

TEST(SqliteDatabaseTests, InvalidSqlThrows)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    EXPECT_THROW(database.execute("THIS IS DEFINITELY NOT SQL;"), SqliteError);
}

TEST(SqliteDatabaseTests, PrepareRequiresAnExecutableStatement)
{
    auto database = SqliteDatabase::inMemory();
    EXPECT_THROW(static_cast<void>(database.prepare({ })), std::invalid_argument);
    EXPECT_THROW(static_cast<void>(database.prepare(" -- comment only\n")), std::invalid_argument);
}

TEST(SqliteDatabaseTests, EmptyBindingsRetainTheirSqlTypes)
{
    auto database = SqliteDatabase::inMemory();
    auto values = database.prepare("SELECT typeof(?1), typeof(?2), ?1, ?2, NULL;");
    values.bindText(1, { });
    EXPECT_THROW(values.bindBlob(2, nullptr, 1), std::invalid_argument);
    values.bindBlob(2, nullptr, 0);
    ASSERT_TRUE(values.step());
    EXPECT_EQ(values.columnText(0), "text");
    EXPECT_EQ(values.columnText(1), "blob");
    EXPECT_TRUE(values.columnText(2).empty());
    EXPECT_TRUE(values.columnBlob(3).empty());
    EXPECT_TRUE(values.columnIsNull(4));
}

TEST(SqliteDatabaseTests, FileDatabasePersistsAcrossConnections)
{
    TemporaryDatabasePath temporary;

    {
        SqliteDatabase database { temporary.path() };

        database.execute("CREATE TABLE example ("
                         "    value TEXT NOT NULL"
                         ");");

        auto insert = database.prepare("INSERT INTO example(value) "
                                       "VALUES(?1);");

        insert.bindText(1, "persistent");

        EXPECT_FALSE(insert.step());
    }

    {
        SqliteDatabase database { temporary.path() };

        auto query = database.prepare("SELECT value FROM example;");

        ASSERT_TRUE(query.step());

        EXPECT_EQ(query.columnText(0), "persistent");
    }
}

TEST(SqliteDatabaseTests, ConnectionInitializationWaitsForConcurrentWriter)
{
    using namespace std::chrono_literals;
    TemporaryDatabasePath temporary;
    SqliteDatabase writer(temporary.path());
    writer.execute("CREATE TABLE example (value TEXT); BEGIN EXCLUSIVE;"
                   "INSERT INTO example VALUES ('committed');");
    std::promise<void> starting;
    auto started = starting.get_future();
    auto reader = std::async(std::launch::async, [&] {
        starting.set_value();
        SqliteDatabase database(temporary.path(), SqliteOpenMode::OpenExisting);
        auto query = database.prepare("SELECT value FROM example");
        return query.step() ? query.columnText(0) : std::string { };
    });
    started.wait();
    const auto waiting = reader.wait_for(100ms);
    writer.execute("COMMIT;");
    EXPECT_EQ(waiting, std::future_status::timeout);
    EXPECT_EQ(reader.get(), "committed");
}

TEST(SqliteTransactionTests, UncommittedTransactionRollsBack)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    database.execute("CREATE TABLE example("
                     "value INTEGER"
                     ");");

    {
        SqliteTransaction transaction { database };

        database.execute("INSERT INTO example(value) "
                         "VALUES(42);");

        // No commit.
    }

    auto query = database.prepare("SELECT COUNT(*) FROM example;");

    ASSERT_TRUE(query.step());

    EXPECT_EQ(query.columnInt(0), 0);
}
