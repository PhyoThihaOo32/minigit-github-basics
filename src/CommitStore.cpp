#include "CommitStore.hpp"

#include <filesystem>
#include <initializer_list>
#include <stdexcept>

namespace minigit
{
    CommitStore::CommitStore(const RepositoryPaths& paths, const FileSystem& fileSystem)
        : paths_(paths), fileSystem_(fileSystem)
    {
    }

    std::vector<std::string> CommitStore::getCommittedFiles(const std::string& commitId) const
    {
        // Match the canonical decimal IDs used by repository validation.
        if (commitId.empty() || commitId.front() == '0'
            || commitId.find_first_not_of("0123456789") != std::string::npos)
        {
            throw std::runtime_error("commit ID must be a positive decimal without leading zeros");
        }

        const auto directory = paths_.commitDirectory(commitId);
        auto manifest = directory / "index.txt";
        for (const auto& path : {paths_.metadataRoot(), directory.parent_path(), directory, manifest})
        {
            if (std::filesystem::is_symlink(fileSystem_.fileStatus(path)))
            {
                throw std::runtime_error("cannot read saved manifest: '" + path.string()
                                         + "' is a symbolic link");
            }
        }

        auto entries = fileSystem_.readIndex(manifest);
        for (std::size_t i = 0; i < entries.size(); ++i)
        {
            const auto& entry = entries[i];
            // Drive prefixes are rooted paths on Windows, even when read on POSIX.
            const bool hasDrivePrefix = entry.size() >= 2 && entry[1] == ':'
                && ((entry[0] >= 'A' && entry[0] <= 'Z') || (entry[0] >= 'a' && entry[0] <= 'z'));

            try
            {
                if (entry.empty() || entry.back() == '/' || hasDrivePrefix
                    || entry.find_first_of("\r\n\\") != std::string::npos
                    || entry.find('\0') != std::string::npos)
                {
                    throw std::runtime_error("expected a project-relative file path using '/'");
                }
                if (paths_.safeRelativeFile(entry) != entry)
                {
                    throw std::runtime_error("path is not normalized");
                }
            }
            catch (const std::runtime_error& error)
            {
                throw std::runtime_error("invalid entry at line " + std::to_string(i + 1)
                                         + " in '" + manifest.string() + "': " + error.what());
            }

            if (i > 0 && entries[i - 1] >= entry)
            {
                throw std::runtime_error("saved manifest '" + manifest.string()
                                         + "' must be sorted and contain no duplicate paths");
            }
        }
        return entries;
    }
}
