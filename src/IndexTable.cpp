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
        if (path.find_first_of("\r\n") != std::string::npos)
        {
            throw std::runtime_error("index path must not contain a line break");
        }

        auto entries = readIndex();
        entries.push_back(path);
        std::sort(entries.begin(), entries.end());
        entries.erase(std::unique(entries.begin(), entries.end()), entries.end());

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
}
