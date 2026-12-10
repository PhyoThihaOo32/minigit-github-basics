#include "CommitStore.hpp"
#include "RepositoryPaths.hpp"
#include "FileSystem.hpp"
#include "TestDirectory.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace minigit;

namespace
{
void writeFixture(const fs::path& path, const std::string& bytes)
{
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << bytes;
    output.close();
    if (!output)
    {
        throw std::runtime_error("could not write fixture: " + path.string());
    }
}

std::string readFixture(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        throw std::runtime_error("could not read fixture: " + path.string());
    }
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

auto snapshot(const fs::path& root)
{
    std::map<fs::path, std::string> entries;
    for (const auto& entry : fs::recursive_directory_iterator(root))
    {
        entries.emplace(entry.path().lexically_relative(root),
                        entry.is_directory() ? "dir" : "file:" + readFixture(entry.path()));
    }
    return entries;
}

template <typename Read>
void expectReadError(const fs::path& root, Read read, const std::string& diagnostic)
{
    const auto before = snapshot(root);
    try
    {
        read();
    }
    catch (const std::runtime_error& error)
    {
        if (std::string(error.what()).find(diagnostic) == std::string::npos)
        {
            throw std::runtime_error("unexpected error: " + std::string(error.what()));
        }
        if (snapshot(root) != before)
        {
            throw std::runtime_error("failed read changed repository contents");
        }
        return;
    }
    throw std::runtime_error("expected a read error mentioning " + diagnostic);
}

void writeCommitRecord(const RepositoryPaths& paths, const std::string& id,
                       const std::string& parent, const std::string& message,
                       const std::string& time)
{
    const auto directory = paths.commitDirectory(id);
    writeFixture(directory / "parent.txt", parent);
    writeFixture(directory / "message.txt", message);
    writeFixture(directory / "time.txt", time);
}

void checkCommitDetails(const fs::path& root, const FileSystem& files)
{
    const RepositoryPaths paths(root);
    const CommitStore store(paths, files);
    const std::string timestamp = "2024-02-29T23:01:32Z";
    const std::string message = "  first line\r\n\nsecond line  \n";
    writeCommitRecord(paths, "1", "", message, timestamp + "\r\n");
    writeCommitRecord(paths, "7", "1\r\n", "later", timestamp + "\n");
    writeCommitRecord(paths, "8", "7", "latest", timestamp);
    writeFixture(paths.headFile(), "8\n");
    writeFixture(paths.indexFile(), "notes.txt\n");
    writeFixture(paths.metadataRoot() / "next-id.txt", "9\n");
    writeFixture(paths.committedFile("1", "notes.txt"), "saved");
    writeFixture(paths.stageFile("notes.txt"), "staged");
    writeFixture(root / "notes.txt", "working");

    const auto before = snapshot(root);
    for (const auto& expected : {CommitInfo{"1", "", message, timestamp},
                                 CommitInfo{"7", "1", "later", timestamp},
                                 CommitInfo{"8", "7", "latest", timestamp}})
    {
        const auto info = store.getCommitInfo(expected.id);
        if (info.id != expected.id || info.parentId != expected.parentId
            || info.message != expected.message || info.time != expected.time)
        {
            throw std::runtime_error("incorrect saved fields for commit " + expected.id);
        }
    }
    if (snapshot(root) != before)
    {
        throw std::runtime_error("reading commit details changed repository contents");
    }

    for (const auto* id : {"", "0", "01", "-1", "+1", "../1", "1/2", "abc"})
    {
        expectReadError(root, [&] { store.getCommitInfo(id); }, "commit ID");
    }
    expectReadError(root, [&] { store.getCommitInfo("99"); }, "commit 99");

    const auto directory = paths.commitDirectory("7");
    const auto readLaterCommit = [&] { store.getCommitInfo("7"); };
    for (const auto* name : {"parent.txt", "message.txt", "time.txt"})
    {
        const auto path = directory / name;
        const auto original = readFixture(path);
        fs::remove(path);
        expectReadError(root, readLaterCommit, name);
        fs::create_directory(path);
        expectReadError(root, readLaterCommit, name);
        fs::remove(path);
        writeFixture(path, original);
    }

    for (const auto& [name, bytes] : std::vector<std::pair<std::string, std::string>>{
             {"parent.txt", "0\n"}, {"parent.txt", "../1"}, {"parent.txt", "1\n\n"},
             {"message.txt", ""}, {"message.txt", " \r\n\t"},
             {"time.txt", "2023-02-29T23:01:32Z"}, {"time.txt", "2024-01-01T24:00:00Z"},
             {"time.txt", "2024-01-01T00:00:00+00:00"}, {"time.txt", timestamp + "\r"}})
    {
        const auto path = directory / name;
        const auto original = readFixture(path);
        writeFixture(path, bytes);
        expectReadError(root, readLaterCommit, name);
        writeFixture(path, original);
    }
}

void checkCommitHistory(const fs::path& root, const FileSystem& files)
{
    const RepositoryPaths paths(root);
    const CommitStore store(paths, files);
    const std::string timestamp = "2026-12-07T12:00:00Z\n";
    writeCommitRecord(paths, "1", "", "first", timestamp);
    writeCommitRecord(paths, "17", "1\r\n", "second", timestamp);
    writeCommitRecord(paths, "9", "17\n", "third", timestamp);
    writeFixture(paths.commitDirectory("12") / "message.txt", "unreachable and incomplete");
    writeFixture(paths.indexFile(), "notes.txt\n");
    writeFixture(paths.metadataRoot() / "next-id.txt", "18\n");
    writeFixture(paths.committedFile("1", "notes.txt"), "saved");
    writeFixture(paths.stageFile("notes.txt"), "staged");
    writeFixture(root / "notes.txt", "working");

    const auto expectHistory = [&](const std::string& head, const std::vector<std::string>& expected) {
        writeFixture(paths.headFile(), head);
        const auto before = snapshot(root);
        if (store.getHistory() != expected || snapshot(root) != before)
        {
            throw std::runtime_error("history was incorrect or changed repository contents");
        }
    };
    expectHistory("", {});
    expectHistory("1", {"1"});
    expectHistory("9\r\n", {"9", "17", "1"});

    const auto readHistory = [&] { store.getHistory(); };
    for (const auto* head : {"0", "09", "x", "../9", "9\n17\n", "\n", "\r\n"})
    {
        writeFixture(paths.headFile(), head);
        expectReadError(root, readHistory, "HEAD");
    }
    fs::remove(paths.headFile());
    expectReadError(root, readHistory, "HEAD");
    fs::create_directory(paths.headFile());
    expectReadError(root, readHistory, "HEAD");
    fs::remove(paths.headFile());

    const auto parent = paths.commitDirectory("17") / "parent.txt";
    writeFixture(paths.headFile(), "9\n");
    writeFixture(parent, "99");
    expectReadError(root, readHistory, "commit 99");
    writeFixture(parent, "invalid");
    expectReadError(root, readHistory, "parent.txt");
    writeFixture(parent, "1");
    fs::remove(paths.commitDirectory("1") / "message.txt");
    expectReadError(root, readHistory, "message.txt");
    writeFixture(parent, "17");
    expectReadError(root, readHistory, "cycle at commit 17");
    writeFixture(parent, "9");
    expectReadError(root, readHistory, "cycle at commit 9");
}

void expectManifestError(const CommitStore& store, const std::string& id,
                         const std::string& diagnostic)
{
    try
    {
        (void)store.getCommittedFiles(id);
    }
    catch (const std::runtime_error& error)
    {
        if (std::string(error.what()).find(diagnostic) == std::string::npos)
        {
            throw std::runtime_error("unexpected manifest error: " + std::string(error.what()));
        }
        return;
    }
    throw std::runtime_error("expected a manifest error for commit '" + id + "'");
}

void checkSavedManifest(const fs::path& root, const FileSystem& files)
{
    const RepositoryPaths paths(root);
    const CommitStore store(paths, files);
    const auto manifest = paths.commitDirectory("1") / "index.txt";
    const auto otherManifest = paths.commitDirectory("2") / "index.txt";
    const std::vector<std::pair<fs::path, std::string>> fixtures{
        {paths.indexFile(), "selected.txt\n"},
        {paths.headFile(), "2\n"},
        {paths.metadataRoot() / "next-id.txt", "3\n"},
        {paths.stageFile("selected.txt"), "staged bytes"},
        {paths.committedFile("1", "main.cpp"), "saved bytes"},
        {otherManifest, "different.txt\n"},
        {root / "main.cpp", "working bytes"},
    };
    for (const auto& [path, bytes] : fixtures)
    {
        writeFixture(path, bytes);
    }
    const auto checkPreserved = [&] {
        for (const auto& [path, bytes] : fixtures)
        {
            if (readFixture(path) != bytes)
            {
                throw std::runtime_error("manifest reader changed " + path.string());
            }
        }
    };
    const std::vector<std::pair<std::string, std::vector<std::string>>> validCases{
        {"docs/notes.txt\nmain.cpp\n", {"docs/notes.txt", "main.cpp"}},
        {"docs/notes.txt\r\nmain.cpp\r\n", {"docs/notes.txt", "main.cpp"}},
        {"docs/notes.txt\nmain.cpp", {"docs/notes.txt", "main.cpp"}},
        {"my..notes.txt\n", {"my..notes.txt"}},
        {"", {}},
    };
    for (const auto& [bytes, expected] : validCases)
    {
        writeFixture(manifest, bytes);
        if (store.getCommittedFiles("1") != expected || readFixture(manifest) != bytes)
        {
            throw std::runtime_error("manifest read changed the entries or bytes");
        }
        checkPreserved();
    }
    if (store.getCommittedFiles("2") != std::vector<std::string>{"different.txt"})
    {
        throw std::runtime_error("manifest reader did not use the requested commit");
    }

    for (const auto* id : {"", "0", "01", "-1", "+1", "../1", "1/2", "abc"})
    {
        expectManifestError(store, id, "commit ID");
    }
    expectManifestError(store, "999", "index.txt");
    if (fs::exists(paths.commitDirectory("999")))
    {
        throw std::runtime_error("manifest reader created a missing commit directory");
    }
    const std::vector<std::string> malformed{
        "\n", "a\rname.txt\n", "../outside.txt\n", ".minigit/HEAD\n",
        "docs/.git/config\n", "/absolute.txt\n", "C:rooted.txt\n", "docs\\notes.txt\n",
        "docs/./notes.txt\n", "docs/\n", "z.txt\na.txt\n", "a.txt\na.txt\n",
        std::string("name\0.txt\n", 10),
    };
    for (const auto& bytes : malformed)
    {
        writeFixture(manifest, bytes);
        expectManifestError(store, "1", "index.txt");
        if (readFixture(manifest) != bytes)
        {
            throw std::runtime_error("manifest reader rewrote invalid data");
        }
        checkPreserved();
    }

#ifndef _WIN32
    // POSIX permissions can exercise an actual open failure for an ordinary file.
    const std::string readableBytes = "main.cpp\n";
    writeFixture(manifest, readableBytes);
    const auto permissions = fs::status(manifest).permissions();
    fs::permissions(manifest, fs::perms::none);
    try
    {
        if (!files.readTextFile(manifest).ok)
        {
            expectManifestError(store, "1", "index.txt");
        }
        else
        {
            std::cout << "Skipped unreadable manifest case: permissions do not prevent reads\n";
        }
    }
    catch (...)
    {
        fs::permissions(manifest, permissions);
        throw;
    }
    fs::permissions(manifest, permissions);
    if (readFixture(manifest) != readableBytes)
    {
        throw std::runtime_error("manifest reader changed an unreadable file");
    }
#endif

    fs::remove(manifest);
    expectManifestError(store, "1", "index.txt");
    if (fs::exists(manifest))
    {
        throw std::runtime_error("manifest reader created a missing manifest");
    }

    const auto sentinel = manifest / "keep.txt";
    writeFixture(sentinel, "directory contents");
    expectManifestError(store, "1", "index.txt");
    if (!fs::is_directory(manifest) || readFixture(sentinel) != "directory contents")
    {
        throw std::runtime_error("manifest reader changed a directory at the index path");
    }
    checkPreserved();
}

void checkSaveCommit(const fs::path& root, const FileSystem& files)
{
    const RepositoryPaths paths(root);
    const CommitStore store(paths, files);

    // Set up a fresh MiniGit repository.
    fs::create_directories(paths.metadataRoot() / "stage");
    fs::create_directories(paths.metadataRoot() / "commits");

    writeFixture(paths.headFile(), "");
    writeFixture(paths.indexFile(), "notes.txt\n");
    writeFixture(paths.metadataRoot() / "next-id.txt", "1\n");

    // Test 1: Save the first commit.
    writeFixture(paths.stageFile("notes.txt"), "staged version\r\n");
    writeFixture(root / "notes.txt", "working version");

    const std::string firstId =
        store.saveCommit({"notes.txt"}, "First commit");

    if (firstId != "1" ||
        readFixture(paths.committedFile("1", "notes.txt")) != "staged version\r\n" ||
        readFixture(paths.commitDirectory("1") / "parent.txt") != "" ||
        readFixture(paths.commitDirectory("1") / "message.txt") != "First commit" ||
        readFixture(paths.commitDirectory("1") / "index.txt") != "notes.txt\n" ||
        readFixture(paths.metadataRoot() / "next-id.txt") != "2\n")
    {
        throw std::runtime_error("saveCommit Test 1 failed");
    }

    const auto firstTime = store.getCommitInfo("1").time;
    if (firstTime.size() != 20 ||
        firstTime[4] != '-' || firstTime[10] != 'T' ||
        firstTime[19] != 'Z')
    {
        throw std::runtime_error("First commit timestamp is invalid");
    }

    // saveCommit must not change HEAD, stage, index or working files.
    if (readFixture(paths.headFile()) != "" ||
        readFixture(paths.indexFile()) != "notes.txt\n" ||
        readFixture(paths.stageFile("notes.txt")) != "staged version\r\n" ||
        readFixture(root / "notes.txt") != "working version")
    {
        throw std::runtime_error("saveCommit changed protected files");
    }

    std::cout << "saveCommit Test 1 passed\n";

    // Test 2: Carry forward unchanged files from the previous commit.
    // Simulate MiniGitManager updating HEAD.
    writeFixture(paths.headFile(), "1");

    writeFixture(paths.stageFile("notes.txt"), "updated notes");
    writeFixture(paths.stageFile("docs/empty.txt"), "");
    writeFixture(root / "notes.txt", "newer unstaged text");

    const std::string secondId = store.saveCommit(
        {"notes.txt", "docs/empty.txt"}, "Second commit");

    if (secondId != "2" ||
        readFixture(paths.commitDirectory("2") / "parent.txt") != "1" ||
        readFixture(paths.committedFile("2", "notes.txt")) != "updated notes" ||
        readFixture(paths.committedFile("2", "docs/empty.txt")) != "" ||
        readFixture(paths.commitDirectory("2") / "index.txt") !=
            "docs/empty.txt\nnotes.txt\n" ||
        readFixture(paths.metadataRoot() / "next-id.txt") != "3\n")
    {
        throw std::runtime_error("saveCommit Test 2 failed");
    }

    // Verify the first snapshot is unchanged.
    if (readFixture(paths.committedFile("1", "notes.txt")) != "staged version\r\n" ||
        readFixture(paths.headFile()) != "1" ||
        readFixture(root / "notes.txt") != "newer unstaged text")
    {
        throw std::runtime_error("Previous snapshot or working files changed");
    }

    std::cout << "saveCommit Test 2 passed\n";

    // Test 3: New commit must carry forward an unselected parent file.
    writeFixture(paths.headFile(), "2");
    writeFixture(paths.stageFile("notes.txt"), "updated again");

    const std::string thirdId =
        store.saveCommit({"notes.txt"}, "Third commit");

    if (thirdId != "3" ||
        readFixture(paths.committedFile("3", "notes.txt")) != "updated again" ||
        readFixture(paths.committedFile("3", "docs/empty.txt")) != "" ||
        readFixture(paths.commitDirectory("3") / "index.txt") !=
            "docs/empty.txt\nnotes.txt\n" ||
        readFixture(paths.metadataRoot() / "next-id.txt") != "4\n")
    {
        throw std::runtime_error("saveCommit Test 3 failed");
    }

    std::cout << "saveCommit Test 3 passed\n";

    // Test 4: Invalid selections must not change the repository.
    const auto before = snapshot(root);

    for (const auto& selected : std::vector<std::vector<std::string>>{
             {},
             {"missing.txt"},
             {"../outside.txt"},
             {".minigit/HEAD"},
             {"notes.txt", "notes.txt"},
             {"C:/outside.txt"}})
    {
        bool failed = false;

        try
        {
            store.saveCommit(selected, "Test message");
        }
        catch (const std::exception&)
        {
            failed = true;
        }

        if (!failed || snapshot(root) != before)
        {
            throw std::runtime_error(
                "saveCommit did not safely reject invalid selection");
        }
    }

    // Also reject a whitespace-only message.
    bool blankMessageFailed = false;

    try
    {
        store.saveCommit({"notes.txt"}, "   \t");
    }
    catch (const std::exception&)
    {
        blankMessageFailed = true;
    }

    if (!blankMessageFailed || snapshot(root) != before)
    {
        throw std::runtime_error("Blank message validation failed");
    }

    std::cout << "saveCommit Test 4 passed\n";
}

void checkSaveCommitErrors(const fs::path& root, const FileSystem& files)
{
    const RepositoryPaths paths(root);
    const CommitStore store(paths, files);

    // Create a fresh repository.
    fs::create_directories(paths.metadataRoot() / "stage");
    fs::create_directories(paths.metadataRoot() / "commits");

    writeFixture(paths.headFile(), "");
    writeFixture(paths.indexFile(), "notes.txt\n");
    writeFixture(paths.metadataRoot() / "next-id.txt", "1\n");
    writeFixture(paths.stageFile("notes.txt"), "staged data");

    // A failed validation must not change any files.
    auto expectSaveError = [&]()
    {
        const auto before = snapshot(root);
        bool failed = false;

        try
        {
            store.saveCommit({"notes.txt"}, "Test commit");
        }
        catch (const std::exception&)
        {
            failed = true;
        }

        if (!failed || snapshot(root) != before)
        {
            throw std::runtime_error(
                "saveCommit error test failed");
        }
    };

    // Test 5: Invalid counter.
    writeFixture(paths.metadataRoot() / "next-id.txt", "abc\n");
    expectSaveError();
    writeFixture(paths.metadataRoot() / "next-id.txt", "1\n");

    // Test 6: Counter overflow.
    const std::string maxId = std::to_string(
        std::numeric_limits<unsigned long long>::max());

    writeFixture(paths.metadataRoot() / "next-id.txt", maxId + "\n");
    expectSaveError();
    writeFixture(paths.metadataRoot() / "next-id.txt", "1\n");

    // Test 7: Invalid HEAD.
    writeFixture(paths.headFile(), "invalid\n");
    expectSaveError();
    writeFixture(paths.headFile(), "");

    // Test 8: Commit ID already exists.
    writeFixture(paths.commitDirectory("1") / "keep.txt", "original");
    expectSaveError();

    if (readFixture(paths.commitDirectory("1") / "keep.txt") != "original")
    {
        throw std::runtime_error("Existing commit was overwritten");
    }

    std::cout << "saveCommit error tests passed\n";
}


void checkSaveCommitReviewFixes(
    const fs::path& root, const FileSystem& files)
{
    // Test 1: Reject newline-only HEAD.
    {
        const fs::path repo = root / "head-test";
        const RepositoryPaths paths(repo);
        const CommitStore store(paths, files);

        fs::create_directories(paths.metadataRoot() / "stage");
        fs::create_directories(paths.metadataRoot() / "commits");

        writeFixture(paths.indexFile(), "notes.txt\n");
        writeFixture(paths.metadataRoot() / "next-id.txt", "1\n");
        writeFixture(paths.stageFile("notes.txt"), "hello");

        for (const std::string badHead : {"\n", "\r\n"})
        {
            writeFixture(paths.headFile(), badHead);

            const auto before = snapshot(repo);
            bool failed = false;

            try
            {
                store.saveCommit({"notes.txt"}, "Test commit");
            }
            catch (const std::exception&)
            {
                failed = true;
            }

            if (!failed || snapshot(repo) != before)
            {
                throw std::runtime_error(
                    "Newline-only HEAD was not safely rejected");
            }
        }

        // A zero-byte HEAD must still be accepted.
        writeFixture(paths.headFile(), "");

        if (store.saveCommit({"notes.txt"}, "First commit") != "1")
        {
            throw std::runtime_error(
                "Zero-byte HEAD was incorrectly rejected");
        }

        std::cout << "saveCommit HEAD regression test passed\n";
    }

    // Test 2: Check paths that differ only in capitalization.
    {
        const fs::path repo = root / "case-test";
        const RepositoryPaths paths(repo);
        const CommitStore store(paths, files);

        fs::create_directories(paths.metadataRoot() / "stage");
        fs::create_directories(paths.metadataRoot() / "commits");

        writeFixture(paths.headFile(), "");
        writeFixture(paths.indexFile(), "NOTES.txt\nnotes.txt\n");
        writeFixture(paths.metadataRoot() / "next-id.txt", "1\n");

        writeFixture(paths.stageFile("notes.txt"), "lowercase");
        writeFixture(paths.stageFile("NOTES.txt"), "uppercase");

        std::error_code error;
        const bool sameSource = fs::equivalent(
            paths.stageFile("notes.txt"),
            paths.stageFile("NOTES.txt"), error);

        if (error)
        {
            throw std::runtime_error(
                "Could not compare staged files");
        }

        if (sameSource)
        {
            // Case-insensitive filesystem:
            // both names refer to the same file.
            const auto before = snapshot(repo);
            bool failed = false;

            try
            {
                store.saveCommit(
                    {"notes.txt", "NOTES.txt"}, "Test aliases");
            }
            catch (const std::exception&)
            {
                failed = true;
            }

            if (!failed || snapshot(repo) != before)
            {
                throw std::runtime_error(
                    "Case alias created a partial snapshot");
            }
        }
        else
        {
            // Case-sensitive filesystem:
            // both names are separate valid files.
            const std::string id = store.saveCommit(
                {"notes.txt", "NOTES.txt"}, "Two distinct files");

            if (id != "1" ||
                readFixture(paths.committedFile("1", "notes.txt")) !=
                    "lowercase" ||
                readFixture(paths.committedFile("1", "NOTES.txt")) !=
                    "uppercase")
            {
                throw std::runtime_error(
                    "Distinct case-sensitive files failed");
            }
        }

        std::cout << "saveCommit case regression test passed\n";
    }
}

void checkUnicodeCommitRecovery(
    const fs::path& root, const FileSystem& files)
{
    const RepositoryPaths paths(root);
    const CommitStore store(paths, files);

    // UTF-8 names: café.txt and CAFÉ.TXT
    const std::string lower = "caf\xC3\xA9.txt";
    const std::string upper = "CAF\xC3\x89.TXT";

    // Prepare a fresh repository.
    fs::create_directories(paths.metadataRoot() / "stage");
    fs::create_directories(paths.metadataRoot() / "commits");

    writeFixture(paths.headFile(), "");
    writeFixture(paths.indexFile(), lower + "\n");
    writeFixture(paths.metadataRoot() / "next-id.txt", "1\n");
    writeFixture(paths.stageFile(lower), "original contents");

    // Save the first commit.
    if (store.saveCommit({lower}, "First commit") != "1")
    {
        throw std::runtime_error("Unicode first commit failed");
    }

    // Simulate MiniGitManager updating HEAD.
    writeFixture(paths.headFile(), "1");

    // Stage another file with different capitalization.
    writeFixture(paths.stageFile(upper), "new contents");

    // Determine whether the parent snapshot treats
    // the two filenames as the same destination.
    const bool sameDestination =
        fs::exists(paths.committedFile("1", upper));

    if (sameDestination)
    {
        // Case-insensitive filesystem: this save must fail
        // without permanently occupying commit ID 2.
        const auto before = snapshot(root);
        bool failed = false;

        try
        {
            store.saveCommit({upper}, "Alias commit");
        }
        catch (const std::exception&)
        {
            failed = true;
        }

        if (!failed ||
            snapshot(root) != before ||
            fs::exists(paths.commitDirectory("2")) ||
            readFixture(paths.metadataRoot() / "next-id.txt") != "2\n")
        {
            throw std::runtime_error(
                "Unicode alias left an incomplete snapshot");
        }

        // Retry with the original filename and the same ID.
        writeFixture(paths.stageFile(lower), "corrected contents");

        if (store.saveCommit({lower}, "Retry commit") != "2" ||
            readFixture(paths.committedFile("2", lower)) !=
                "corrected contents")
        {
            throw std::runtime_error(
                "Commit ID was not reusable after failure");
        }
    }
    else
    {
        // Case-sensitive filesystem: both names are distinct.
        if (store.saveCommit({upper}, "Distinct files") != "2" ||
            readFixture(paths.committedFile("2", lower)) !=
                "original contents" ||
            readFixture(paths.committedFile("2", upper)) !=
                "new contents")
        {
            throw std::runtime_error(
                "Case-sensitive Unicode commit failed");
        }
    }

    std::cout << "saveCommit Unicode recovery test passed\n";
}

void checkCounterReplacement(const fs::path& root, const FileSystem& files)
{
    const RepositoryPaths paths(root);
    const CommitStore store(paths, files);
    const auto counter = paths.metadataRoot() / "next-id.txt";
    const auto working = root / "notes.txt";
    const auto staged = paths.stageFile("notes.txt");

    fs::create_directories(staged.parent_path());
    fs::create_directories(paths.commitDirectory("1").parent_path());
    writeFixture(counter, "1\n");
    writeFixture(paths.headFile(), "");
    writeFixture(paths.indexFile(), "notes.txt\n");
    fs::create_hard_link(counter, working);
    fs::create_hard_link(counter, staged);

    if (store.saveCommit({"notes.txt"}, "Save linked file") != "1"
        || readFixture(counter) != "2\n"
        || readFixture(working) != "1\n"
        || readFixture(staged) != "1\n"
        || readFixture(paths.committedFile("1", "notes.txt")) != "1\n")
    {
        throw std::runtime_error("Updating next-id.txt changed the hard-linked file bytes");
    }

    if (fs::exists(paths.commitDirectory("1") / "next-id.tmp"))
    {
        throw std::runtime_error("Counter replacement left temporary files in the snapshot");
    }
    std::cout << "saveCommit counter replacement regression test passed\n";
}

} // namespace

int main()
{
    TestDirectory testDir;
    std::error_code error;

    if (!testDir.create(fs::temp_directory_path(),
                        "commit_store_tests", error))
    {
        std::cerr << "Could not create test folder: "
                  << error.message() << "\n";
        return 1;
    }

    fs::path folder = testDir.path();

    try
    {
        FileSystem fileSystem;

        // Test 1: No .minigit folder
        {
            fs::path root = folder / "test1";
            fs::create_directory(root);

            RepositoryPaths paths(root);
            CommitStore store(paths, fileSystem);

            if (fs::exists(root / ".minigit"))
            {
                throw std::runtime_error("Test 1 failed: .minigit was created");
            }

            std::cout << "Test 1 passed\n";
        }

        // Test 2: .minigit exists as a regular file
        {
            fs::path root = folder / "test2";
            fs::create_directory(root);

            fs::path metadata = root / ".minigit";
            std::ofstream(metadata) << "original";

            RepositoryPaths paths(root);
            CommitStore store(paths, fileSystem);

            std::ifstream input(metadata);
            std::string text;
            std::getline(input, text);

            if (!fs::is_regular_file(metadata) || text != "original")
            {
                throw std::runtime_error("Test 2 failed: metadata changed");
            }

            std::cout << "Test 2 passed\n";
        }

        // Test 3: Existing repository data
        {
            fs::path root = folder / "test3";
            fs::create_directories(root / ".minigit" / "stage");
            fs::create_directories(root / ".minigit" / "commits");

            fs::path metadata = root / ".minigit";

            std::ofstream(metadata / "HEAD") << "";
            std::ofstream(metadata / "index.txt") << "notes.txt\n";
            std::ofstream(metadata / "next-id.txt") << "1\n";
            std::ofstream(metadata / "keep.txt") << "original";

            RepositoryPaths paths(root);
            CommitStore store(paths, fileSystem);

            std::ifstream input(metadata / "keep.txt");
            std::string text;
            std::getline(input, text);

            std::ifstream index(metadata / "index.txt");
            std::string indexText;
            std::getline(index, indexText);

            std::ifstream nextId(metadata / "next-id.txt");
            std::string id;
            std::getline(nextId, id);

            if (text != "original" || indexText != "notes.txt" || id != "1"
                || !fs::is_directory(metadata / "stage")
                || !fs::is_directory(metadata / "commits")
                || !fs::is_regular_file(metadata / "HEAD"))
            {
                throw std::runtime_error("Test 3 failed: repository data changed");
            }

            std::cout << "Test 3 passed\n";
        }

        checkSavedManifest(folder / "saved-manifest", fileSystem);
        checkCommitDetails(folder / "commit-details", fileSystem);
        checkCommitHistory(folder / "commit-history", fileSystem);
        checkSaveCommit(folder / "save-commit", fileSystem);
        checkSaveCommitErrors(folder / "save-commit-errors", fileSystem);
        checkSaveCommitReviewFixes(folder / "review-fixes", fileSystem);
        checkUnicodeCommitRecovery(folder / "unicode-recovery", fileSystem);
        checkCounterReplacement(folder / "counter-replacement", fileSystem);

        if (!testDir.cleanup(error))
        {
            std::cerr << "Cleanup failed: " << error.message() << "\n";
            return 1;
        }

        std::cout << "All CommitStore tests passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
