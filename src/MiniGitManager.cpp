#include "MiniGitManager.hpp"
#include "CommitMetadata.hpp"
#include "CommitStore.hpp"
#include "IndexTable.hpp"
#include <filesystem>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>


namespace minigit
{

namespace
{

namespace fs = std::filesystem;

using detail::isPositiveDecimalId;
using detail::withoutFinalLineEnding;

// Compare canonical decimal IDs without converting them, so huge values
// cannot overflow an integer type.
bool isGreaterId(const std::string& left, const std::string& right)
{
    if (left.size() != right.size())
    {
        return left.size() > right.size();
    }
    return left > right;
}

std::runtime_error damaged(const fs::path& path, const std::string& problem)
{
    return std::runtime_error("damaged MiniGit repository: '" + path.string()
                              + "' " + problem
                              + ". Fix or remove .minigit before running init again");
}

void validateSourcePath(const FileSystem& fileSystem,
                        const fs::path& root,
                        const fs::path& relative)
{
    fs::path current = root;
    for (auto part = relative.begin(); part != relative.end(); ++part)
    {
        current /= *part;
        const auto status = fileSystem.fileStatus(current);
        const bool finalPart = std::next(part) == relative.end();
        if (status.type() == fs::file_type::not_found)
        {
            throw std::runtime_error("working file does not exist: '" + current.string() + "'");
        }
        if (fs::is_symlink(status))
        {
            throw std::runtime_error("working file path contains a symbolic link: '"
                                     + current.string() + "'");
        }
        if (finalPart ? !fs::is_regular_file(status) : !fs::is_directory(status))
        {
            throw std::runtime_error(finalPart
                                         ? "working path is not a regular file: '" + current.string() + "'"
                                         : "working file path has a non-directory ancestor: '"
                                               + current.string() + "'");
        }
    }
}

void validateStageTarget(const FileSystem& fileSystem,
                         const fs::path& stageRoot,
                         const fs::path& relative)
{
    fs::path current = stageRoot;
    for (auto part = relative.begin(); part != relative.end(); ++part)
    {
        current /= *part;
        const auto status = fileSystem.fileStatus(current);
        if (status.type() == fs::file_type::not_found)
        {
            return;
        }
        if (fs::is_symlink(status))
        {
            throw std::runtime_error("staging path contains a symbolic link: '"
                                     + current.string() + "'");
        }

        const bool finalPart = std::next(part) == relative.end();
        if (finalPart ? !fs::is_regular_file(status) : !fs::is_directory(status))
        {
            throw std::runtime_error(finalPart
                                         ? "staged destination is not a regular file: '"
                                               + current.string() + "'"
                                         : "staging path has a non-directory ancestor: '"
                                               + current.string() + "'");
        }
    }
}

} // namespace

MiniGitManager::MiniGitManager(const RepositoryPaths& paths,
                               const FileSystem& fileSystem)
    : paths_(paths), fileSystem_(fileSystem)
{
}

void MiniGitManager::init()
{
    const fs::path& metadataRoot = paths_.metadataRoot();

    // Inspect before writing anything. fileStatus does not follow a final link.
    const auto rootStatus = fileSystem_.fileStatus(metadataRoot);
    if (rootStatus.type() == fs::file_type::not_found)
    {
        createRepository();
        std::cout << "Initialized empty MiniGit repository in "
                  << metadataRoot.string() << '\n';
        return;
    }

    if (fs::is_symlink(rootStatus))
    {
        throw damaged(metadataRoot, "is a symbolic link, not a directory");
    }
    if (!fs::is_directory(rootStatus))
    {
        throw damaged(metadataRoot, "exists but is not a directory");
    }

    // Validation only reads; a damaged repository is reported, never repaired.
    validateRepository();
    std::cout << "MiniGit repository already initialized in "
              << metadataRoot.string() << '\n';
}

void MiniGitManager::add(const std::string& argument)
{
    const fs::path& metadataRoot = paths_.metadataRoot();
    const auto metadataStatus = fileSystem_.fileStatus(metadataRoot);
    if (metadataStatus.type() == fs::file_type::not_found)
    {
        throw std::runtime_error("MiniGit repository is not initialized: '"
                                 + metadataRoot.string() + "'");
    }
    if (fs::is_symlink(metadataStatus))
    {
        throw damaged(metadataRoot, "is a symbolic link, not a directory");
    }
    if (!fs::is_directory(metadataStatus))
    {
        throw damaged(metadataRoot, "exists but is not a directory");
    }

    validateRepository();

    if (argument.find_first_of("\r\n") != std::string::npos)
    {
        throw std::runtime_error("File path must not contain a line break");
    }
    const std::string path = paths_.safeRelativeFile(argument);
    const fs::path relative(path);
    validateSourcePath(fileSystem_, paths_.projectRoot(), relative);
    validateStageTarget(fileSystem_, metadataRoot / "stage", relative);

    IndexTable index(paths_, fileSystem_);

    const auto replaceResult = fileSystem_.replaceFile(paths_.projectRoot() / relative, paths_.stageFile(path));
    try
    {
        index.addPath(path);
    }
    catch (const std::exception& failure)
    {
        throw std::runtime_error("file was staged successfully, but the index update failed "
                                 "and may be incomplete: " + std::string(failure.what()));
    }
        if (!replaceResult.cleanupOk)
    {
        std::cerr << "Warning: " << path << " was staged and indexed, but "
                  << replaceResult.cleanupError << '\n';
    }
    std::cout << "Added " << path << '\n';
}

void MiniGitManager::commit(const std::string& message)
{
    if (message.find_first_not_of(" \t\r\n\f\v") == std::string::npos)
    {
        throw std::runtime_error("Commit message cannot be empty");
    }

    requireDirectory(paths_.metadataRoot());
    validateRepository();

    const IndexTable index(paths_, fileSystem_);
    auto selectedPaths = index.readIndex();
    if (selectedPaths.empty())
    {
        throw std::runtime_error("Nothing to commit");
    }

    std::vector<fs::path> stagedFiles;
    stagedFiles.reserve(selectedPaths.size());
    for (const auto& selected : selectedPaths)
    {
        if (paths_.safeRelativeFile(selected) != selected)
        {
            throw std::runtime_error("Selected path is not normalized: '" + selected + "'");
        }
        stagedFiles.push_back(paths_.stageFile(selected));
    }
    if (!fileSystem_.checkStage(stagedFiles, selectedPaths))
    {
        throw std::runtime_error("A selected staged file is missing or invalid");
    }

    const CommitStore store(paths_, fileSystem_);
    std::string commitId;
    try
    {
        commitId = store.saveCommit(selectedPaths, message);
    }
    catch (const std::exception& failure)
    {
        throw std::runtime_error("Could not save commit: " + std::string(failure.what()));
    }

    auto headPath = paths_.headFile();
    if (!fileSystem_.updateHEAD(headPath, commitId))
    {
        throw std::runtime_error("Saved commit " + commitId
                                 + " but could not update HEAD; stage and index were preserved");
    }

    auto stagePath = paths_.metadataRoot() / "stage";
    auto indexPath = paths_.indexFile();
    if (!fileSystem_.clearStage(selectedPaths, stagePath, indexPath))
    {
        throw std::runtime_error("HEAD now points to commit " + commitId
                                 + " but stage cleanup failed and may be incomplete; the index was not cleared");
    }
    try
    {
        index.clearIndex();
    }
    catch (const std::exception& failure)
    {
        throw std::runtime_error("HEAD now points to commit " + commitId
                                 + " and the stage was cleaned, but index cleanup failed: "
                                 + failure.what());
    }

    std::cout << "Committed " << commitId << '\n';
}

void MiniGitManager::log() const
{
    requireDirectory(paths_.metadataRoot());
    validateRepository();

    const CommitStore store(paths_, fileSystem_);
    const auto history = store.getHistory();
    if (history.empty())
    {
        std::cout << "No commits yet\n";
        return;
    }

    for (auto id = history.begin(); id != history.end(); ++id)
    {
        const auto info = store.getCommitInfo(*id);
        if (id != history.begin())
        {
            std::cout << '\n';
        }
        std::cout << "Commit: " << info.id << '\n'
                  << "Parent: " << (info.parentId.empty() ? "none" : info.parentId) << '\n'
                  << "Time: " << info.time << '\n'
                  << "Message: " << info.message;
        if (info.message.back() != '\n')
        {
            std::cout << '\n';
        }
    }
}

void MiniGitManager::createRepository() const
{
    const fs::path& metadataRoot = paths_.metadataRoot();

    // create_directories also creates .minigit itself and any missing parents.
    fileSystem_.createDirectories(metadataRoot / "stage");
    fileSystem_.createDirectories(metadataRoot / "commits");

    // HEAD and index.txt start as zero-byte files; next-id.txt ends with LF.
    writeMetadata(paths_.headFile(), "");
    writeMetadata(paths_.indexFile(), "");
    writeMetadata(metadataRoot / "next-id.txt", "1\n");
}

void MiniGitManager::writeMetadata(const std::filesystem::path& path,
                                   const std::string& text) const
{
    const WriteResult result = fileSystem_.writeTextFile(path, text);
    if (!result.ok)
    {
        throw std::runtime_error("could not initialize repository: " + result.error);
    }
}

void MiniGitManager::validateRepository() const
{
    const fs::path& metadataRoot = paths_.metadataRoot();

    requireDirectory(metadataRoot / "stage");
    requireDirectory(metadataRoot / "commits");

    const std::string headText = readMetadata(paths_.headFile());
    const std::string head = withoutFinalLineEnding(headText);
    (void)readMetadata(paths_.indexFile());
    for (const auto& entry : IndexTable(paths_, fileSystem_).readIndex())
    {
        if (entry.empty() || entry.find_first_of("\r\n") != std::string::npos)
        {
            throw damaged(paths_.indexFile(), "contains an invalid entry");
        }
    }
    const fs::path nextIdFile = metadataRoot / "next-id.txt";
    const std::string nextId = withoutFinalLineEnding(readMetadata(nextIdFile));

    // No commits means a zero-byte HEAD, not an empty line.
    if (!headText.empty() && !isPositiveDecimalId(head))
    {
        throw damaged(paths_.headFile(), "must be empty or hold one positive commit ID");
    }
    if (!isPositiveDecimalId(nextId))
    {
        throw damaged(nextIdFile, "must hold one positive commit ID");
    }
    if (!head.empty() && !isGreaterId(nextId, head))
    {
        throw damaged(nextIdFile, "must be greater than the commit ID in HEAD");
    }
}

void MiniGitManager::requireDirectory(const std::filesystem::path& path) const
{
    const auto status = fileSystem_.fileStatus(path);
    if (status.type() == fs::file_type::not_found)
    {
        throw damaged(path, "is missing");
    }
    if (fs::is_symlink(status))
    {
        throw damaged(path, "is a symbolic link, not a directory");
    }
    if (!fs::is_directory(status))
    {
        throw damaged(path, "is not a directory");
    }
}

std::string MiniGitManager::readMetadata(const std::filesystem::path& path) const
{
    const auto status = fileSystem_.fileStatus(path);
    if (status.type() == fs::file_type::not_found)
    {
        throw damaged(path, "is missing");
    }
    if (fs::is_symlink(status))
    {
        throw damaged(path, "is a symbolic link, not a regular file");
    }
    if (!fs::is_regular_file(status))
    {
        throw damaged(path, "is not a regular file");
    }

    const ReadResult result = fileSystem_.readTextFile(path);
    if (!result.ok)
    {
        throw damaged(path, "could not be read: " + result.error);
    }
    return result.text;
}

} // namespace minigit
