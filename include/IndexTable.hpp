#pragma once

#include "FileSystem.hpp"
#include "RepositoryPaths.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace minigit
{

// Manage selected project-relative paths in the root .minigit/index.txt.
class IndexTable
{
public:
    // Copy the index location. fileSystem must outlive this object.
    IndexTable(const RepositoryPaths& paths, const FileSystem& fileSystem);

    // Copy indexPath_ to a local path before calling FileSystem::readIndex(),
    // whose existing API takes a non-const reference. Keep this method const.
    std::vector<std::string> readIndex() const;

    // The caller validates paths first; reject CR/LF here before writing entries.
    // Store sorted, unique entries; an already canonical selection is not rewritten.
    void addPath(const std::string& path) const;

    // Only unselect a path; preserve its working file.
    void removePath(const std::string& path) const;

    // Replace the existing index with an empty file, preserving hard links to the previous file.
    void clearIndex() const;

private:
    std::filesystem::path indexPath_;
    const FileSystem& fileSystem_;
};

} // namespace minigit
