#include "CommitStore.hpp"

namespace minigit
{
    CommitStore::CommitStore(const RepositoryPaths& paths, const FileSystem& fileSystem)
        : paths_(paths), fileSystem_(fileSystem)
    {
    }
}