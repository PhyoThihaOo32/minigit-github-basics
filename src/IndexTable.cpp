#include "IndexTable.hpp"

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
}
