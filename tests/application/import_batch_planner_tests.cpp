#include <gtest/gtest.h>

#include "application/import_batch_planner.hpp"

using namespace afterimage;

TEST(ImportBatchPlannerTests, PairsRawWithJpeg)
{
    ImportBatchPlanner planner;

    const auto plan = planner.plan({ "roll/IMG_0001.CR3", "roll/IMG_0001.JPG" });

    ASSERT_EQ(plan.imports.size(), 1u);

    EXPECT_EQ(plan.imports[0].primaryPath, std::filesystem::path { "roll/IMG_0001.CR3" });

    ASSERT_EQ(plan.imports[0].companionPaths.size(), 1u);

    EXPECT_EQ(plan.imports[0].companionPaths[0], std::filesystem::path { "roll/IMG_0001.JPG" });

    EXPECT_TRUE(plan.ignoredPaths.empty());

    EXPECT_TRUE(plan.ambiguousPaths.empty());
}

TEST(ImportBatchPlannerTests, PairsMrwWithThm)
{
    ImportBatchPlanner planner;

    const auto plan = planner.plan({ "camera/PICT0001.MRW", "camera/PICT0001.THM" });

    ASSERT_EQ(plan.imports.size(), 1u);

    EXPECT_EQ(plan.imports[0].primaryPath, std::filesystem::path { "camera/PICT0001.MRW" });

    ASSERT_EQ(plan.imports[0].companionPaths.size(), 1u);

    EXPECT_EQ(plan.imports[0].companionPaths[0], std::filesystem::path { "camera/PICT0001.THM" });
}

TEST(ImportBatchPlannerTests, RawCanHaveMultipleCompanions)
{
    ImportBatchPlanner planner;

    const auto plan = planner.plan({ "camera/PHOTO.MRW", "camera/PHOTO.JPG", "camera/PHOTO.THM" });

    ASSERT_EQ(plan.imports.size(), 1u);

    EXPECT_EQ(plan.imports[0].primaryPath, std::filesystem::path { "camera/PHOTO.MRW" });

    ASSERT_EQ(plan.imports[0].companionPaths.size(), 2u);

    EXPECT_EQ(plan.imports[0].companionPaths[0], std::filesystem::path { "camera/PHOTO.JPG" });

    EXPECT_EQ(plan.imports[0].companionPaths[1], std::filesystem::path { "camera/PHOTO.THM" });
}

TEST(ImportBatchPlannerTests, StandaloneRawIsImported)
{
    ImportBatchPlanner planner;

    const auto plan = planner.plan({ "roll/IMG_0001.NEF" });

    ASSERT_EQ(plan.imports.size(), 1u);

    EXPECT_EQ(plan.imports[0].primaryPath, std::filesystem::path { "roll/IMG_0001.NEF" });

    EXPECT_TRUE(plan.imports[0].companionPaths.empty());
}

TEST(ImportBatchPlannerTests, StandaloneJpegIsImported)
{
    ImportBatchPlanner planner;

    const auto plan = planner.plan({ "roll/IMG_0001.JPG" });

    ASSERT_EQ(plan.imports.size(), 1u);

    EXPECT_EQ(plan.imports[0].primaryPath, std::filesystem::path { "roll/IMG_0001.JPG" });
}

TEST(ImportBatchPlannerTests, StandaloneThumbnailIsIgnored)
{
    ImportBatchPlanner planner;

    const auto plan = planner.plan({ "camera/PICT0001.THM" });

    EXPECT_TRUE(plan.imports.empty());

    ASSERT_EQ(plan.ignoredPaths.size(), 1u);

    EXPECT_EQ(plan.ignoredPaths[0], std::filesystem::path { "camera/PICT0001.THM" });
}

TEST(ImportBatchPlannerTests, UnknownFileTypeIsIgnored)
{
    ImportBatchPlanner planner;

    const auto plan = planner.plan({ "roll/notes.txt" });

    EXPECT_TRUE(plan.imports.empty());

    ASSERT_EQ(plan.ignoredPaths.size(), 1u);

    EXPECT_EQ(plan.ignoredPaths[0], std::filesystem::path { "roll/notes.txt" });
}

TEST(ImportBatchPlannerTests, SameStemInDifferentDirectoriesDoesNotPair)
{
    ImportBatchPlanner planner;

    const auto plan = planner.plan({ "roll1/IMG_0001.CR3", "roll2/IMG_0001.JPG" });

    ASSERT_EQ(plan.imports.size(), 2u);

    EXPECT_EQ(plan.imports[0].primaryPath, std::filesystem::path { "roll1/IMG_0001.CR3" });

    EXPECT_EQ(plan.imports[1].primaryPath, std::filesystem::path { "roll2/IMG_0001.JPG" });
}

TEST(ImportBatchPlannerTests, MultipleRawFilesWithSameStemAreAmbiguous)
{
    ImportBatchPlanner planner;

    const auto plan
        = planner.plan({ "roll/IMG_0001.CR2", "roll/IMG_0001.NEF", "roll/IMG_0001.JPG" });

    EXPECT_TRUE(plan.imports.empty());

    EXPECT_TRUE(plan.ignoredPaths.empty());

    ASSERT_EQ(plan.ambiguousPaths.size(), 3u);

    EXPECT_EQ(plan.ambiguousPaths[0], std::filesystem::path { "roll/IMG_0001.CR2" });

    EXPECT_EQ(plan.ambiguousPaths[1], std::filesystem::path { "roll/IMG_0001.JPG" });

    EXPECT_EQ(plan.ambiguousPaths[2], std::filesystem::path { "roll/IMG_0001.NEF" });
}

TEST(ImportBatchPlannerTests, DuplicateInputPathIsOnlyProcessedOnce)
{
    ImportBatchPlanner planner;

    const auto plan = planner.plan(
        { "roll/IMG_0001.CR3", "roll/IMG_0001.CR3", "roll/IMG_0001.JPG", "roll/IMG_0001.JPG" });

    ASSERT_EQ(plan.imports.size(), 1u);

    EXPECT_EQ(plan.imports[0].primaryPath, std::filesystem::path { "roll/IMG_0001.CR3" });

    ASSERT_EQ(plan.imports[0].companionPaths.size(), 1u);
}

TEST(ImportBatchPlannerTests, PlansMixedSelection)
{
    ImportBatchPlanner planner;

    const auto plan = planner.plan({ "camera/PICT0001.MRW", "camera/PICT0001.THM",

        "camera/IMG_0002.CR3", "camera/IMG_0002.JPG",

        "camera/IMG_0003.NEF",

        "camera/IMG_0004.JPG",

        "camera/readme.txt" });

    ASSERT_EQ(plan.imports.size(), 4u);

    EXPECT_EQ(plan.imports[0].primaryPath, std::filesystem::path { "camera/IMG_0002.CR3" });

    EXPECT_EQ(plan.imports[1].primaryPath, std::filesystem::path { "camera/IMG_0003.NEF" });

    EXPECT_EQ(plan.imports[2].primaryPath, std::filesystem::path { "camera/IMG_0004.JPG" });

    EXPECT_EQ(plan.imports[3].primaryPath, std::filesystem::path { "camera/PICT0001.MRW" });

    ASSERT_EQ(plan.ignoredPaths.size(), 1u);

    EXPECT_EQ(plan.ignoredPaths[0], std::filesystem::path { "camera/readme.txt" });

    EXPECT_TRUE(plan.ambiguousPaths.empty());
}