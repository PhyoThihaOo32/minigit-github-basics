#include "IndexTable.hpp"
#include "RepositoryPaths.hpp"
#include "FileSystem.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <stdexcept>
#include <chrono>
#include <iterator>

namespace fs = std::filesystem;
using namespace minigit;

int main()
{
    // Create a unique temporary folder for this test run.
    auto number = std::chrono::steady_clock::now().time_since_epoch().count();

    fs::path folder = fs::temp_directory_path() /
                      ("index_table_tests_" + std::to_string(number));

    if (!fs::create_directory(folder))
    {
        std::cerr << "Could not create test folder\n";
        return 1;
    }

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

        fs::remove_all(folder);
        std::cout << "All IndexTable tests passed\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << "\n";
        fs::remove_all(folder);
        return 1;
    }
}
