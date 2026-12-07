#include "CommitStore.hpp"
#include "RepositoryPaths.hpp"
#include "FileSystem.hpp"
#include "TestDirectory.hpp"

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
