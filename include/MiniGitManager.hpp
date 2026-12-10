#pragma once

#include "FileSystem.hpp"
#include "RepositoryPaths.hpp"

#include <string>

namespace minigit
{

// Coordinate commands. M2 construction uses only the completed M1 classes.
class MiniGitManager
{
public:
    // Both dependencies must outlive this object. Construction changes no files.
    MiniGitManager(const RepositoryPaths& paths, const FileSystem& fileSystem);

    // References to temporary dependencies would dangle after construction.
    MiniGitManager(const RepositoryPaths&& paths, const FileSystem& fileSystem) = delete;
    MiniGitManager(const RepositoryPaths& paths, const FileSystem&& fileSystem) = delete;
    MiniGitManager(const RepositoryPaths&& paths, const FileSystem&& fileSystem) = delete;

    // Create a new layout, preserve a valid existing repo, or throw on damage.
    // Print the success/already-initialized message; the CLI prints errors.
    void init();

    // Stage one working file and add its project-relative path to the index.
    void add(const std::string& argument);

    // Save the selected files, update HEAD, then clear the committed selections.
    void commit(const std::string& message);
    void log() const;
    void status() const;

private:
    //M2: Initializing Repository
    void createRepository() const;
    void writeMetadata(const std::filesystem::path& path, const std::string& text) const;
    void validateRepository() const;
    void requireDirectory(const std::filesystem::path& path) const;
    std::string readMetadata(const std::filesystem::path& path) const;

    const RepositoryPaths& paths_;
    const FileSystem& fileSystem_;
};

} // namespace minigit
