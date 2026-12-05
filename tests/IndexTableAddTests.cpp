#include "IndexTable.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace
{

void require(bool condition, const std::string& message)
{
    if (!condition)
    {
        throw std::runtime_error("addPath: " + message);
    }
}

void writeFixture(const fs::path& path, const std::string& bytes)
{
    fs::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    require(static_cast<bool>(output), "could not write fixture " + path.string());
}

std::string readFixture(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    require(static_cast<bool>(input), "could not open fixture " + path.string());
    const std::string bytes{std::istreambuf_iterator<char>(input),
                            std::istreambuf_iterator<char>()};
    require(!input.bad(), "could not read fixture " + path.string());
    return bytes;
}

template <typename Operation>
void expectFailure(Operation operation, const std::string& label,
                   const std::string& reason = {})
{
    bool threw = false;
    try
    {
        operation();
    }
    catch (const std::runtime_error& error)
    {
        threw = true;
        const std::string message = error.what();
        require(message.find("index.txt") != std::string::npos,
                label + " must identify the index: " + message);
        if (!reason.empty())
        {
            require(message.find(reason) != std::string::npos,
                    label + " must report " + reason + ": " + message);
        }
    }
    require(threw, label + " must throw std::runtime_error");
}

// On Windows, filesystem permissions maps write removal to the read-only file
// attribute. On POSIX, it removes write permission bits. Restore on every exit.
class ReadOnlyIndex
{
public:
    explicit ReadOnlyIndex(const fs::path& path)
        : path_(path), original_(fs::status(path).permissions())
    {
        fs::permissions(path_, fs::perms::owner_read | fs::perms::group_read
                               | fs::perms::others_read, fs::perm_options::replace);
    }

    ReadOnlyIndex(const ReadOnlyIndex&) = delete;
    ReadOnlyIndex& operator=(const ReadOnlyIndex&) = delete;

    ~ReadOnlyIndex()
    {
        std::error_code ignored;
        fs::permissions(path_, original_, fs::perm_options::replace, ignored);
    }

    void restore()
    {
        fs::permissions(path_, original_, fs::perm_options::replace);
    }

private:
    fs::path path_;
    fs::perms original_;
};

} // namespace

// Runs inside the TestDirectory owned and cleaned up by IndexTableTests.cpp.
void runAddPathTests(const fs::path& testRoot)
{
    const fs::path root = testRoot / "add-path-project";
    const minigit::RepositoryPaths paths(root);
    const minigit::FileSystem fileSystem;
    const minigit::IndexTable table(paths, fileSystem);
    const auto index = paths.indexFile();

    const std::vector<std::pair<fs::path, std::string>> neighbors = {
        {root / "notes.txt", "working version\r\n"},
        {paths.metadataRoot() / "stage" / "notes.txt", "staged version\n"},
        {paths.metadataRoot() / "HEAD", "1\n"},
        {paths.metadataRoot() / "next-id.txt", "2\n"},
        {paths.metadataRoot() / "commits" / "1" / "files" / "notes.txt", "saved version"},
        {paths.metadataRoot() / "unrelated.txt", "unrelated bytes"}
    };
    for (const auto& fixture : neighbors)
    {
        writeFixture(fixture.first, fixture.second);
    }
    const auto checkNeighbors = [&] {
        for (const auto& fixture : neighbors)
        {
            require(readFixture(fixture.first) == fixture.second,
                    "changed unrelated data at " + fixture.first.string());
        }
    };
    const auto checkIndex = [&](const std::string& expected, const std::string& label = "add") {
        require(readFixture(index) == expected, label + ": unexpected index bytes");
        checkNeighbors();
    };

    writeFixture(index, "");
    table.addPath("notes.txt");
    checkIndex("notes.txt\n");
    table.addPath("notes.txt");
    checkIndex("notes.txt\n");

    writeFixture(index, "");
    table.addPath("z.txt");
    table.addPath("a.txt");
    table.addPath("docs/notes.txt");
    checkIndex("a.txt\ndocs/notes.txt\nz.txt\n");

    writeFixture(index, "notes.txt\n");
    table.addPath("my-notes.txt");
    table.addPath("notes.txt");
    checkIndex("my-notes.txt\nnotes.txt\n");

    writeFixture(index, "z.txt\na.txt\na.txt\n");
    table.addPath("a.txt");
    checkIndex("a.txt\nz.txt\n");

    // An existing selection must still trigger a rewrite if either invariant fails.
    writeFixture(index, "z.txt\r\na.txt");
    table.addPath("a.txt");
    checkIndex("a.txt\nz.txt\n", "sort unsorted unique entries");

    writeFixture(index, "a.txt\r\nz.txt\r\nz.txt");
    table.addPath("a.txt");
    checkIndex("a.txt\nz.txt\n", "deduplicate an already sorted index");

    // Case-sensitive comparisons preserve distinct spellings.
    writeFixture(index, "notes.txt\n");
    table.addPath("Notes.txt");
    checkIndex("Notes.txt\nnotes.txt\n");

    for (const std::string invalid : {"", "bad\nname.txt", "bad\rname.txt"})
    {
        writeFixture(index, "notes.txt\n");
        expectFailure([&] { table.addPath(invalid); }, "invalid entry");
        checkIndex("notes.txt\n");
    }

    // A malformed stored entry must not be copied into a newly written index.
    for (const std::string malformed : {"\nnotes.txt\n", "bad\rname.txt\n",
                                        "notes.txt\r\n\r\n", "notes.txt\r"})
    {
        writeFixture(index, malformed);
        expectFailure([&] { table.addPath("new.txt"); }, "invalid stored entry");
        checkIndex(malformed);
    }

    fs::remove(index);
    expectFailure([&] { table.addPath(""); }, "empty entry", "must not be empty");
    require(!fs::exists(index), "created a missing index for an empty entry");
    expectFailure([&] { table.addPath("notes.txt"); }, "missing index");
    require(!fs::exists(index), "created a missing index");
    checkNeighbors();

    fs::create_directory(index);
    const auto sentinel = index / "keep.txt";
    writeFixture(sentinel, "keep directory contents");
    expectFailure([&] { table.addPath("notes.txt"); }, "directory index");
    require(fs::is_directory(index), "replaced the index directory");
    require(readFixture(sentinel) == "keep directory contents", "changed directory sentinel");
    checkNeighbors();
    fs::remove(sentinel);
    fs::remove(index);

    // Reject an index link even when the selection is already canonical.
    const auto linkTarget = root / "linked-index-target.txt";
    const std::string targetBytes = "existing.txt\n";
    writeFixture(linkTarget, targetBytes);
    std::error_code linkError;
    fs::create_symlink(linkTarget, index, linkError);
#ifdef _WIN32
    if (linkError)
    {
        // Windows runners may not have permission to create symbolic links.
        std::cout << "SKIPPED: addPath symbolic-link checks: " << linkError.message() << '\n';
    }
    else
#endif
    {
        require(!linkError, "could not create index link: " + linkError.message());
        const auto checkLink = [&](const fs::path& expectedTarget) {
            require(fs::is_symlink(fs::symlink_status(index)),
                    "removed or replaced the index link");
            require(fs::read_symlink(index) == expectedTarget, "changed the index link target");
            checkNeighbors();
        };
        expectFailure([&] { table.addPath("existing.txt"); },
                      "canonical selection through a linked index", "symbolic link");
        expectFailure([&] { table.addPath("new.txt"); },
                      "new selection through a linked index", "symbolic link");
        checkLink(linkTarget);
        require(readFixture(linkTarget) == targetBytes, "changed bytes through the index link");
        fs::remove(index);

        const auto missingTarget = root / "missing-index-target.txt";
        fs::create_symlink(missingTarget, index);
        expectFailure([&] { table.addPath("new.txt"); }, "dangling index link", "symbolic link");
        checkLink(missingTarget);
        require(!fs::exists(missingTarget), "created the dangling index link's target");
        fs::remove(index);
    }

    // Read succeeds, a canonical repeat performs no write, and a needed write
    // really fails. Checking unchanged bytes also catches premature truncation.
    const std::string originalBytes = "a.txt\r\nz.txt";
    writeFixture(index, originalBytes);
    ReadOnlyIndex readOnly(index);
    require(table.readIndex() == std::vector<std::string>({"a.txt", "z.txt"}),
            "read-only fixture must remain readable");
    table.addPath("a.txt");
    checkIndex(originalBytes);
    expectFailure([&] { table.addPath("b.txt"); }, "write denied after successful read");
    checkIndex(originalBytes);
    readOnly.restore();
}
