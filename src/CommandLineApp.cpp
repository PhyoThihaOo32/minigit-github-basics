#include "CommandLineApp.hpp"
#include "MiniGitManager.hpp"

#include <exception>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace minigit
{

int CommandLineApp::run(int argc, char* argv[]) const
{
    try
    {
        // Validate command shape before inspecting or changing the project.
        const std::string usage = "Usage: minigit init | minigit add <file> | minigit commit -m \"<message>\" | minigit log";
        if (argc < 2)
        {
            throw std::runtime_error("No command provided. " + usage);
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
        else if (command == "commit")
        {
            if (argc != 4 || std::string_view(argv[2]) != "-m")
            {
                throw std::runtime_error("Usage: minigit commit -m \"<message>\"");
            }
            if (std::string_view(argv[3]).find_first_not_of(" \t\r\n\f\v") == std::string_view::npos)
            {
                throw std::runtime_error("Commit message must contain non-whitespace text");
            }
        }
        else if (command == "log")
        {
            if (argc != 2)
            {
                throw std::runtime_error("log does not accept extra arguments. Usage: minigit log");
            }
        }
        else
        {
            throw std::runtime_error("Unknown command '" + command + "'. " + usage);
        }

        // The manager stores references, so these named dependencies outlive it.
        const RepositoryPaths paths(std::filesystem::current_path());
        const FileSystem fileSystem;
        MiniGitManager manager(paths, fileSystem);
        if (command == "init")
        {
            manager.init();
        }
        else if (command == "add")
        {
            manager.add(argv[2]);
        }
        else if (command == "commit")
        {
            manager.commit(argv[3]);
        }
        else
        {
            manager.log();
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
