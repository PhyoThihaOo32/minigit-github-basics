#include "IndexTable.hpp"

#include <algorithm>
#include <stdexcept>

namespace minigit
{
    IndexTable::IndexTable(const RepositoryPaths& paths,
                           const FileSystem& fileSystem)
        : fileSystem_(fileSystem)
    {
        indexPath_ = paths.indexFile();
    }

    std::vector<std::string> IndexTable::readIndex() const
    {
        // FileSystem::readIndex takes a non-const path reference even though
        // reading must not change the path stored by this const wrapper.
        auto indexPath = indexPath_;
        return fileSystem_.readIndex(indexPath);
    }

    void IndexTable::addPath(const std::string& path) const
    {
        // The manager checks path safety. Here, keep each entry on one line.
        const auto validateEntry = [this](const std::string& entry) {
            if (entry.empty() || entry.find_first_of("\r\n") != std::string::npos)
            {
                throw std::runtime_error("Invalid entry for '" + indexPath_.string()
                                         + "': a path must be nonempty and contain no CR or LF");
            }
        };
        validateEntry(path);

        // Inspect the link itself before the reader or writer can follow it.
        if (std::filesystem::is_symlink(fileSystem_.fileStatus(indexPath_)))
        {
            throw std::runtime_error("Could not update index '" + indexPath_.string()
                                     + "': index must not be a symbolic link");
        }

        // Read first: a missing or unreadable index must never be recreated.
        const auto existing = readIndex();
        for (const auto& entry : existing)
        {
            validateEntry(entry);
        }

        auto entries = existing;
        entries.push_back(path);
        std::sort(entries.begin(), entries.end());
        entries.erase(std::unique(entries.begin(), entries.end()), entries.end());

        // Preserve even CRLF bytes or a missing final LF when no change is needed.
        if (entries == existing)
        {
            return;
        }

        std::string text;
        for (const auto& entry : entries)
        {
            text += entry;
            text += '\n';
        }
        const auto result = fileSystem_.writeTextFile(indexPath_, text);
        if (!result.ok)
        {
            throw std::runtime_error("Could not update index: " + result.error);
        }
    }
}
