#include "IndexTable.hpp"

#include <algorithm>
#include <filesystem>
#include <stdexcept>
#include <system_error>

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
        namespace fs = std::filesystem;
        const std::string indexName = "index '" + indexPath_.string() + "'";
        const std::string errorPrefix = "could not clear " + indexName + ": ";
        const auto parent = indexPath_.parent_path();
        if (!fs::is_directory(fileSystem_.fileStatus(parent)))
        {
            throw std::runtime_error(errorPrefix + "expected an existing metadata directory");
        }
        if (!fs::is_regular_file(fileSystem_.fileStatus(indexPath_)))
        {
            throw std::runtime_error(errorPrefix + "expected an existing regular file");
        }

        // Reserve a directory beside the index so the rename stays on the same
        // filesystem. Other hard links keep pointing to the old index bytes.
        for (int attempt = 0; attempt < 100; ++attempt)
        {
            const auto scratch = parent / (".minigit-index-clear-" + std::to_string(attempt));
            std::error_code error;
            if (!fs::create_directory(scratch, error))
            {
                if (error && error != std::errc::file_exists)
                {
                    throw std::runtime_error(errorPrefix + "could not create temporary directory: "
                                             + error.message());
                }
                continue;
            }

            const auto replacement = scratch / "replacement";
            const auto result = fileSystem_.writeTextFile(replacement, "");
            std::string failure;
            if (result.ok)
            {
                fs::rename(replacement, indexPath_, error);
                if (error)
                {
                    failure = "could not replace the index: " + error.message();
                }
            }
            else
            {
                failure = "could not write an empty replacement: " + result.error;
            }

            std::error_code cleanupError;
            fs::remove_all(scratch, cleanupError);
            if (cleanupError)
            {
                const std::string cleanupFailure = "could not remove temporary directory '" + scratch.string()
                    + "': " + cleanupError.message();
                if (failure.empty())
                {
                    throw std::runtime_error("cleared " + indexName + ", but " + cleanupFailure);
                }
                failure += "; " + cleanupFailure;
            }
            if (!failure.empty())
            {
                throw std::runtime_error(errorPrefix + failure);
            }
            return;
        }

        throw std::runtime_error(errorPrefix + "could not reserve a temporary directory");
    }
}
