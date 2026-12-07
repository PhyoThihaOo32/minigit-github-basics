#include "IndexTable.hpp"
#include "RepositoryPaths.hpp"
#include "FileSystem.hpp"
#include "TestDirectory.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <stdexcept>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace minigit;

void runAddPathTests(const fs::path& testRoot);

namespace
{

std::string readBytes(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        throw std::runtime_error("Could not open fixture for reading: " + path.string());
    }
    return std::string(std::istreambuf_iterator<char>(input),
                       std::istreambuf_iterator<char>());
}

void writeBytes(const fs::path& path, const std::string& contents)
{
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    output.close();
    if (!output)
    {
        throw std::runtime_error("Could not write fixture: " + path.string());
    }
}

void checkReadResult(const fs::path& projectRoot,
                     const std::string& contents,
                     const std::vector<std::string>& expected,
                     const std::string& label)
{
    FileSystem fileSystem;
    const RepositoryPaths paths(projectRoot);
    fs::create_directories(paths.metadataRoot());
    writeBytes(paths.indexFile(), contents);
    const auto neighboringFile = paths.metadataRoot() / "neighbor.txt";
    writeBytes(neighboringFile, "neighbor bytes\r\nkeep exactly these bytes");
    const std::string originalIndex = readBytes(paths.indexFile());
    const std::string originalNeighbor = readBytes(neighboringFile);

    const IndexTable table(paths, fileSystem);
    const auto entries = table.readIndex();
    if (entries != expected)
    {
        throw std::runtime_error(label + ": entries differ from the stored lines");
    }
    if (readBytes(paths.indexFile()) != originalIndex)
    {
        throw std::runtime_error(label + ": index bytes changed during reading");
    }
    if (readBytes(neighboringFile) != originalNeighbor)
    {
        throw std::runtime_error(label + ": neighboring repository file changed");
    }
}

void checkReadFailure(const fs::path& projectRoot, bool directoryAtIndex)
{
    FileSystem fileSystem;
    const RepositoryPaths paths(projectRoot);
    fs::create_directories(paths.metadataRoot());
    const auto neighboringFile = paths.metadataRoot() / "neighbor.txt";
    writeBytes(neighboringFile, "preserve neighbor\n");

    if (directoryAtIndex)
    {
        fs::create_directory(paths.indexFile());
    }

    const IndexTable table(paths, fileSystem);
    try
    {
        (void)table.readIndex();
        throw std::runtime_error("readIndex should fail for a missing or directory index");
    }
    catch (const std::runtime_error& failure)
    {
        const std::string message = failure.what();
        if (message.find("index.txt") == std::string::npos)
        {
            throw std::runtime_error(
                "readIndex failure should identify index.txt: " + message);
        }
    }

    if (fs::exists(paths.indexFile()) != directoryAtIndex)
    {
        throw std::runtime_error("readIndex created or removed the index path on failure");
    }
    if (readBytes(neighboringFile) != "preserve neighbor\n")
    {
        throw std::runtime_error("neighboring repository file changed on read failure");
    }
}

void checkClearIndex(const fs::path& projectRoot)
{
    const FileSystem fileSystem;
    const RepositoryPaths paths(projectRoot);
    const IndexTable table(paths, fileSystem);
    const auto index = paths.indexFile();
    const auto metadata = paths.metadataRoot();
    const std::vector<std::pair<fs::path, std::string>> preserved = {
        {projectRoot / "notes.txt", "working bytes\r\n"},
        {metadata / "stage" / "notes.txt", "staged bytes\n"},
        {paths.headFile(), "1\n"},
        {metadata / "next-id.txt", "2\n"},
        {metadata / "commits" / "1" / "files" / "notes.txt", "saved bytes"},
    };
    for (const auto& [path, bytes] : preserved)
    {
        fs::create_directories(path.parent_path());
        writeBytes(path, bytes);
    }
    const auto checkPreserved = [&] {
        for (const auto& [path, bytes] : preserved)
        {
            if (readBytes(path) != bytes)
            {
                throw std::runtime_error("clearIndex changed " + path.string());
            }
        }
    };
    const auto expectRejection = [&] {
        try
        {
            table.clearIndex();
        }
        catch (const std::runtime_error& failure)
        {
            if (std::string(failure.what()).find("index.txt") == std::string::npos)
            {
                throw std::runtime_error("clearIndex error should identify index.txt");
            }
            return;
        }
        throw std::runtime_error("clearIndex accepted an invalid index path");
    };

    expectRejection();
    if (fs::exists(index))
    {
        throw std::runtime_error("clearIndex created a missing index");
    }
    checkPreserved();

    writeBytes(index, "notes.txt\ndocs/notes.txt\n");
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        table.clearIndex();
        if (!fs::is_regular_file(fs::symlink_status(index)) || fs::file_size(index) != 0)
        {
            throw std::runtime_error("clearIndex must leave a zero-byte index.txt");
        }
        checkPreserved();
    }

    fs::remove(index);
    fs::create_directory(index);
    const auto sentinel = index / "keep.txt";
    writeBytes(sentinel, "keep the directory contents");
    expectRejection();
    if (!fs::is_directory(index) || readBytes(sentinel) != "keep the directory contents")
    {
        throw std::runtime_error("clearIndex changed the directory at index.txt");
    }
    checkPreserved();
}

} // namespace

int main()
{
    // Create a temporary folder using the team's helper.
    TestDirectory testDir;
    std::error_code error;

    if (!testDir.create(fs::temp_directory_path(),
                        "index_table_tests", error))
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
            RepositoryPaths paths(folder);
            IndexTable table(paths, fileSystem);

            if (fs::exists(folder / ".minigit"))
            {
                throw std::runtime_error("Test 1 failed: .minigit was created");
            }

            std::cout << "Test 1 passed\n";
        }

        // Test 2: .minigit exists but index.txt is missing
        {
            fs::create_directory(folder / ".minigit");
            std::ofstream(folder / ".minigit" / "keep.txt") << "original";

            RepositoryPaths paths(folder);
            IndexTable table(paths, fileSystem);

            std::ifstream file(folder / ".minigit" / "keep.txt");
            std::string text;
            std::getline(file, text);

            if (text != "original")
            {
                throw std::runtime_error("Test 2 failed: keep.txt changed");
            }
            if (fs::exists(folder / ".minigit" / "index.txt"))
            {
                throw std::runtime_error("Test 2 failed: index.txt was created");
            }

            std::cout << "Test 2 passed\n";
        }

        // Test 3: index.txt already has data
        {
            fs::path index = folder / ".minigit" / "index.txt";
            std::string original = "notes.txt\nmain.cpp\n";

            {
                std::ofstream file(index, std::ios::binary);
                file << original;

                if (!file)
                {
                    throw std::runtime_error("Could not write test index");
                }
            }

            RepositoryPaths paths(folder);
            IndexTable table(paths, fileSystem);

            std::ifstream input(index, std::ios::binary);
            std::string text((std::istreambuf_iterator<char>(input)),
                             std::istreambuf_iterator<char>());

            if (text != original)
            {
                throw std::runtime_error("Test 3 failed: index.txt changed");
            }

            std::cout << "Test 3 passed\n";
        }
        // IT-2: return complete entries exactly as stored, without sorting or
        // deduplication, and preserve repository data while reading.
        const fs::path readerProject = folder / "reader-project";
        fs::create_directory(readerProject);
        checkReadResult(readerProject, "", {}, "empty index");
        checkReadResult(readerProject,
                        "src/main.cpp\nREADME.md\ndocs/notes.txt\n",
                        {"src/main.cpp", "README.md", "docs/notes.txt"},
                        "populated nested index");
        checkReadResult(readerProject,
                        "zeta.txt\nalpha.txt\nzeta.txt\ndocs/notes.txt\n",
                        {"zeta.txt", "alpha.txt", "zeta.txt", "docs/notes.txt"},
                        "unsorted duplicate index");
        checkReadResult(readerProject,
                        "docs/notes.txt\r\nREADME.md\r\n",
                        {"docs/notes.txt", "README.md"},
                        "CRLF index");

        const fs::path missingProject = folder / "missing-index-project";
        fs::create_directory(missingProject);
        checkReadFailure(missingProject, false);

        const fs::path directoryProject = folder / "directory-index-project";
        fs::create_directory(directoryProject);
        checkReadFailure(directoryProject, true);

        runAddPathTests(folder);
        checkClearIndex(folder / "clear-index-project");

        if (!testDir.cleanup(error))
        {
            std::cerr << "Cleanup failed: " << error.message() << "\n";
            return 1;
        }

        std::cout << "All IndexTable tests passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
