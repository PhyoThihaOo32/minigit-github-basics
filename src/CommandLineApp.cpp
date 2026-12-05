#include "CommandLineApp.hpp"
#include "MiniGitManager.hpp"

#include <exception>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace minigit
{

int CommandLineApp::run(int argc, char* argv[]) const
{
    try
    {
        // Validate command shape before inspecting or changing the project.
        if (argc < 2)
        {
            throw std::runtime_error(
                "No command provided. Usage: minigit init | minigit add <file>");
        }
        const std::string command = argv[1];

        if (command == "init")
        {
            if (argc != 2)
            {
                throw std::runtime_error("init does not accept extra arguments. Usage: minigit init");
            }
        }
        else if (command == "add")
        {
            if (argc != 3)
            {
                throw std::runtime_error(
                    "add requires exactly one file argument. Usage: minigit add <file>");
            }
        }
        else
        {
            throw std::runtime_error("Unknown command '" + command
                                     + "'. Usage: minigit init | minigit add <file>");
        }

        // The manager stores references, so these named dependencies outlive it.
        const RepositoryPaths paths(std::filesystem::current_path());
        const FileSystem fileSystem;
        MiniGitManager manager(paths, fileSystem);
        if (command == "init")
        {
            manager.init();
        }
        else
        {
            // Let manager failures reach the existing CLI error handler below.
            manager.add(argv[2]);
        }
        return 0;
    }
    catch (const std::exception& failure)
    {
        std::cerr << "Error: " << failure.what() << '\n';
        return 1;
    }
}

} // namespace minigit
