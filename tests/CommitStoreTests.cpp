#include "CommitStore.hpp"
#include "RepositoryPaths.hpp"
#include "FileSystem.hpp"
#include "TestDirectory.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <system_error>

namespace fs = std::filesystem;
using namespace minigit;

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
