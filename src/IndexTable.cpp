#include "IndexTable.hpp"

#include <algorithm>
#include <filesystem>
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
        const std::string indexName = "index '" + indexPath_.string() + "'";
        if (path.empty())
        {
            throw std::runtime_error(indexName + " entry path must not be empty");
        }
        if (path.find_first_of("\r\n") != std::string::npos)
        {
            throw std::runtime_error(indexName + " entry path must not contain a line break");
        }

        if (std::filesystem::is_symlink(fileSystem_.fileStatus(indexPath_)))
        {
            throw std::runtime_error(indexName + " is a symbolic link");
        }

        const auto currentEntries = readIndex();
        for (const auto& entry : currentEntries)
        {
            if (entry.empty() || entry.find_first_of("\r\n") != std::string::npos)
            {
                throw std::runtime_error(indexName + " contains an invalid entry");
            }
        }

        auto entries = currentEntries;
        entries.push_back(path);
        std::sort(entries.begin(), entries.end());
        entries.erase(std::unique(entries.begin(), entries.end()), entries.end());

        if (entries == currentEntries)
        {
            return;
        }

        std::string contents;
        for (const auto& entry : entries)
        {
            contents += entry;
            contents += '\n';
        }

        const auto result = fileSystem_.writeTextFile(indexPath_, contents);
        if (!result.ok)
        {
            throw std::runtime_error("could not update index: " + result.error);
        }
    }

    void IndexTable::clearIndex() const
    {
        const std::string errorPrefix = "could not clear index '" + indexPath_.string() + "': ";
        // The text writer can create missing paths. Cleanup requires an existing index.
        if (!std::filesystem::is_directory(fileSystem_.fileStatus(indexPath_.parent_path())))
        {
            throw std::runtime_error(errorPrefix + "expected an existing metadata directory");
        }
        if (!std::filesystem::is_regular_file(fileSystem_.fileStatus(indexPath_)))
        {
            throw std::runtime_error(errorPrefix + "expected an existing regular file");
        }

        const auto result = fileSystem_.writeTextFile(indexPath_, "");
        if (!result.ok)
        {
            throw std::runtime_error("could not clear index: " + result.error);
        }
    }
}
