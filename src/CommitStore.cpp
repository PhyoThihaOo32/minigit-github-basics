#include "CommitStore.hpp"
#include "CommitMetadata.hpp"
#include <algorithm>
#include <filesystem>
#include <initializer_list>
#include <stdexcept>
#include <unordered_set>
#include <limits>
#include <ctime>
#include <iomanip>
#include <set>
#include <sstream>
#include <system_error>
#include <cctype>

namespace minigit
{
    namespace
    {
        std::string readRecord(const FileSystem& files, const std::filesystem::path& path)
        {
            if (std::filesystem::is_symlink(files.fileStatus(path)))
            {
                throw std::runtime_error("cannot read '" + path.string() + "': symbolic link");
            }
            auto result = files.readTextFile(path);
            if (!result.ok)
            {
                throw std::runtime_error(result.error);
            }
            return result.text;
        }

        bool isUtcTimestamp(const std::string& time)
        {
            const std::string format = "0000-00-00T00:00:00Z";
            if (time.size() != format.size())
            {
                return false;
            }
            for (std::size_t i = 0; i < format.size(); ++i)
            {
                const char expected = format[i];
                if (expected == '0' ? (time[i] < '0' || time[i] > '9') : time[i] != expected)
                {
                    return false;
                }
            }

            const int year = std::stoi(time.substr(0, 4));
            const int month = std::stoi(time.substr(5, 2));
            const int day = std::stoi(time.substr(8, 2));
            const int hour = std::stoi(time.substr(11, 2));
            const int minute = std::stoi(time.substr(14, 2));
            const int second = std::stoi(time.substr(17, 2));
            if (month < 1 || month > 12 || hour > 23 || minute > 59 || second > 59)
            {
                return false;
            }
            const int monthLengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
            const bool leapYear = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
            const int lastDay = monthLengths[month - 1] + (month == 2 && leapYear ? 1 : 0);
            return day >= 1 && day <= lastDay;
        }
    }

    CommitStore::CommitStore(const RepositoryPaths& paths, const FileSystem& fileSystem)
        : paths_(paths), fileSystem_(fileSystem)
    {
    }

    std::vector<std::string> CommitStore::getHistory() const
    {
        if (!std::filesystem::is_directory(fileSystem_.fileStatus(paths_.metadataRoot())))
        {
            throw std::runtime_error("cannot read HEAD: '" + paths_.metadataRoot().string()
                                     + "' must be an existing directory");
        }

        const auto headPath = paths_.headFile();
        const auto head = readRecord(fileSystem_, headPath);
        if (head.empty())
        {
            return {};
        }

        std::string id = detail::withoutFinalLineEnding(head);
        if (!detail::isPositiveDecimalId(id))
        {
            throw std::runtime_error("invalid commit ID in '" + headPath.string() + "'");
        }

        std::vector<std::string> history;
        std::unordered_set<std::string> visited;
        while (!id.empty())
        {
            if (!visited.insert(id).second)
            {
                throw std::runtime_error("commit history contains a cycle at commit " + id);
            }
            const auto info = getCommitInfo(id);
            history.push_back(info.id);
            id = info.parentId;
        }
        return history;
    }

    CommitInfo CommitStore::getCommitInfo(const std::string& commitId) const
    {
        if (!detail::isPositiveDecimalId(commitId))
        {
            throw std::runtime_error("commit ID must be a positive decimal without leading zeros");
        }

        const auto directory = paths_.commitDirectory(commitId);
        for (const auto& path : {paths_.metadataRoot(), directory.parent_path(), directory})
        {
            if (!std::filesystem::is_directory(fileSystem_.fileStatus(path)))
            {
                throw std::runtime_error("cannot read commit " + commitId + ": '" + path.string()
                                         + "' must be an existing directory");
            }
        }

        const auto parentPath = directory / "parent.txt";
        const auto parent = detail::withoutFinalLineEnding(readRecord(fileSystem_, parentPath));
        if (!parent.empty() && !detail::isPositiveDecimalId(parent))
        {
            throw std::runtime_error("invalid parent commit ID in '" + parentPath.string() + "'");
        }

        const auto messagePath = directory / "message.txt";
        const auto message = readRecord(fileSystem_, messagePath);
        if (message.find_first_not_of(" \t\n\r\f\v") == std::string::npos)
        {
            throw std::runtime_error("empty or blank commit message in '" + messagePath.string() + "'");
        }

        const auto timePath = directory / "time.txt";
        const auto time = detail::withoutFinalLineEnding(readRecord(fileSystem_, timePath));
        if (!isUtcTimestamp(time))
        {
            throw std::runtime_error("invalid UTC timestamp in '" + timePath.string()
                                     + "': expected YYYY-MM-DDTHH:MM:SSZ");
        }
        return {commitId, parent, message, time};
    }

    std::vector<std::string> CommitStore::getCommittedFiles(const std::string& commitId) const
    {
        if (!detail::isPositiveDecimalId(commitId))
        {
            throw std::runtime_error("commit ID must be a positive decimal without leading zeros");
        }

        const auto directory = paths_.commitDirectory(commitId);
        auto manifest = directory / "index.txt";
        for (const auto& path : {paths_.metadataRoot(), directory.parent_path(), directory, manifest})
        {
            if (std::filesystem::is_symlink(fileSystem_.fileStatus(path)))
            {
                throw std::runtime_error("cannot read saved manifest: '" + path.string() + "' is a symbolic link");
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
                throw std::runtime_error("invalid entry at line " + std::to_string(i + 1) + " in '" + manifest.string() + "': " + error.what());
            }

            if (i > 0 && entries[i - 1] >= entry)
            {
                throw std::runtime_error("saved manifest '" + manifest.string() + "' must be sorted and contain no duplicate paths");
            }
        }
        return entries;
    }

    std::string CommitStore::saveCommit( const std::vector<std::string>& selectedPaths, const std::string& message) const
    {
        // Validate message and selected files.
        if (message.find_first_not_of(" \t\n\r\f\v") == std::string::npos)
        {
            throw std::runtime_error("Commit message cannot be empty");
        }

        if (selectedPaths.empty())
        {
            throw std::runtime_error("Nothing to commit");
        }

        std::unordered_set<std::string> uniquePaths;

        for (const auto& path : selectedPaths)
        {
            if (path.empty() ||
                path.find_first_of("\r\n\\") != std::string::npos ||
                path.find('\0') != std::string::npos ||
                path.back() == '/')
            {
                throw std::runtime_error("Invalid selected file path");
            }

            // Reject Windows drive paths on every platform.
            if (path.size() >= 2 &&
                std::isalpha(static_cast<unsigned char>(path[0])) &&
                path[1] == ':')
            {
                throw std::runtime_error("Invalid Windows drive path");
            }

            if (paths_.safeRelativeFile(path) != path)
            {
                throw std::runtime_error("Selected file path is not normalized");
            }

            if (!uniquePaths.insert(path).second)
            {
                throw std::runtime_error("Duplicate selected path: " + path);
            }
        }

        // Validate metadata directories.
        const auto metadataRoot = paths_.metadataRoot();
        const auto commitsRoot = metadataRoot / "commits";

        for (const auto& directory : {metadataRoot, commitsRoot})
        {
            const auto status = fileSystem_.fileStatus(directory);

            if (std::filesystem::is_symlink(status) ||
                !std::filesystem::is_directory(status))
            {
                throw std::runtime_error(
                    "Invalid metadata directory: " + directory.string());
            }
        }

        // Read the previous commit ID.
        const std::string rawHead =
            readRecord(fileSystem_, paths_.headFile());

        const std::string parentId =
            detail::withoutFinalLineEnding(rawHead);

        // A fresh repository has a zero-byte HEAD.
        // A newline-only HEAD is invalid.
        if (!rawHead.empty() && parentId.empty())
        {
            throw std::runtime_error("Invalid empty HEAD file");
        }

        if (!parentId.empty() && !detail::isPositiveDecimalId(parentId))
        {
            throw std::runtime_error("Invalid commit ID in HEAD");
        }

        // Read the next available commit ID.
        const auto counterPath = metadataRoot / "next-id.txt";
        const auto counterStatus = fileSystem_.fileStatus(counterPath);

        if (std::filesystem::is_symlink(counterStatus) ||
            !std::filesystem::is_regular_file(counterStatus))
        {
            throw std::runtime_error("Invalid next-id.txt file");
        }

        const std::string nextId = detail::withoutFinalLineEnding(
            readRecord(fileSystem_, counterPath));

        if (!detail::isPositiveDecimalId(nextId))
        {
            throw std::runtime_error("Invalid next commit ID");
        }

        unsigned long long number;

        try
        {
            number = std::stoull(nextId);
        }
        catch (const std::out_of_range&)
        {
            throw std::runtime_error("Commit ID is too large");
        }

        if (number == std::numeric_limits<unsigned long long>::max())
        {
            throw std::runtime_error("Commit ID overflow");
        }

        // next-id must be greater than HEAD.
        if (!parentId.empty() &&
            (nextId.size() < parentId.size() ||
            (nextId.size() == parentId.size() && nextId <= parentId)))
        {
            throw std::runtime_error(
                "Next commit ID must be greater than HEAD");
        }

        const std::string followingId = std::to_string(number + 1);
        const auto commitPath = paths_.commitDirectory(nextId);

        // Never overwrite an occupied commit ID.
        if (fileSystem_.fileStatus(commitPath).type() !=
            std::filesystem::file_type::not_found)
        {
            throw std::runtime_error("Commit ID already exists: " + nextId);
        }

        // Read the previous snapshot.
        std::vector<std::string> previousFiles;

        if (!parentId.empty())
        {
            getCommitInfo(parentId);
            previousFiles = getCommittedFiles(parentId);
        }

        // Validate all source files before writing.
        auto checkSource = [&](const std::filesystem::path& root,
                            const std::string& relativePath)
        {
            std::filesystem::path current = root;
            const auto rootStatus = fileSystem_.fileStatus(current);

            if (std::filesystem::is_symlink(rootStatus) ||
                !std::filesystem::is_directory(rootStatus))
            {
                throw std::runtime_error(
                    "Invalid source directory: " + current.string());
            }

            for (const auto& part : std::filesystem::path(relativePath))
            {
                current /= part;
                const auto status = fileSystem_.fileStatus(current);

                if (std::filesystem::is_symlink(status))
                {
                    throw std::runtime_error(
                        "Source contains a symbolic link: " + current.string());
                }

                if (current == root / relativePath)
                {
                    if (!std::filesystem::is_regular_file(status))
                    {
                        throw std::runtime_error(
                            "Missing or invalid source file: " + current.string());
                    }
                }
                else if (!std::filesystem::is_directory(status))
                {
                    throw std::runtime_error(
                        "Invalid source folder: " + current.string());
                }
            }
        };

        for (const auto& path : selectedPaths)
        {
            checkSource(metadataRoot / "stage", path);
        }

        for (const auto& path : previousFiles)
        {
            if (uniquePaths.count(path) == 0)
            {
                checkSource(paths_.commitDirectory(parentId) / "files", path);
            }
        }

        // Build a complete sorted snapshot.
        std::set<std::string> allFiles(previousFiles.begin(),
                                    previousFiles.end());

        for (const auto& path : selectedPaths)
        {
            allFiles.insert(path);
        }

        // Reject file/folder naming conflicts.
        for (const auto& path : allFiles)
        {
            auto parent = std::filesystem::path(path).parent_path();

            while (!parent.empty())
            {
                if (allFiles.count(parent.generic_string()) != 0)
                {
                    throw std::runtime_error(
                        "File and folder path conflict: " + path);
                }

                parent = parent.parent_path();
            }
        }

        // Check whether commit storage is case-insensitive.
        // Compare the same directory using different capitalization.
        std::error_code caseError;
        const auto alternateCommits = metadataRoot / "COMMITS";

        const bool alternateExists =
            std::filesystem::exists(alternateCommits, caseError);

        if (caseError)
        {
            throw std::runtime_error(
                "Could not check commit directory case sensitivity");
        }

        bool caseInsensitive = false;

        if (alternateExists)
        {
            caseInsensitive = std::filesystem::equivalent(
                commitsRoot, alternateCommits, caseError);

            if (caseError)
            {
                throw std::runtime_error(
                    "Could not compare commit directories");
            }
        }

        if (caseInsensitive)
        {
            // Compare destination paths without ASCII letter case.
            std::set<std::string> destinations;

            for (const auto& path : allFiles)
            {
                std::string normalized = path;

                std::transform(
                    normalized.begin(), normalized.end(),
                    normalized.begin(),
                    [](unsigned char ch)
                    {
                        return static_cast<char>(std::tolower(ch));
                    });

                if (!destinations.insert(normalized).second)
                {
                    throw std::runtime_error(
                        "Paths point to the same commit destination: " + path);
                }
            }

            // Check file/folder conflicts with different capitalization.
            for (const auto& path : destinations)
            {
                auto parent = std::filesystem::path(path).parent_path();

                while (!parent.empty())
                {
                    if (destinations.count(parent.generic_string()) != 0)
                    {
                        throw std::runtime_error(
                            "Commit file/folder destination conflict");
                    }

                    parent = parent.parent_path();
                }
            }
        }

        // Reject selected paths that refer to the same staged file.
        // This catches notes.txt and NOTES.txt on Windows and
        // case-insensitive Mac filesystems before writing anything.
        for (std::size_t i = 0; i < selectedPaths.size(); ++i)
        {
            for (std::size_t j = i + 1; j < selectedPaths.size(); ++j)
            {
                const auto first = paths_.stageFile(selectedPaths[i]);
                const auto second = paths_.stageFile(selectedPaths[j]);

                std::error_code aliasError;
                const bool sameFile = std::filesystem::equivalent(first, second, aliasError);

                if (aliasError)
                {
                    throw std::runtime_error(
                        "Could not compare staged file paths");
                }

                if (sameFile)
                {
                    throw std::runtime_error(
                        "Selected paths refer to the same staged file");
                }
            }
        }

        // Generate UTC timestamp.
        std::time_t now = std::time(nullptr);
        std::tm utc{};

    #ifdef _WIN32
        if (gmtime_s(&utc, &now) != 0)
    #else
        if (gmtime_r(&now, &utc) == nullptr)
    #endif
        {
            throw std::runtime_error("Could not get UTC time");
        }

        std::ostringstream timeText;
        timeText << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ") << '\n';

        // Start creating the new commit.
        std::error_code error;

        if (!std::filesystem::create_directory(commitPath, error))
        {
            throw std::runtime_error(
                "Could not create commit directory: "
                + commitPath.string() + ": " + error.message());
        }
        try
        {
            fileSystem_.createDirectories(commitPath / "files");

            // Copy each snapshot file exactly once.
            for (const auto& path : allFiles)
            {
                std::filesystem::path source;

                if (uniquePaths.count(path) != 0)
                {
                    source = paths_.stageFile(path);
                }
                else
                {
                    source = paths_.committedFile(parentId, path);
                }

                const auto destination = paths_.committedFile(nextId, path);

                try
                {
                    fileSystem_.createDirectories(destination.parent_path());
                    fileSystem_.copy(source, destination);
                }
                catch (const std::exception& e)
                {
                    throw std::runtime_error(
                        "Could not copy snapshot file '" + path + "': " + e.what());
                }
            }

            // Helper for writing checked metadata records.
            auto writeRecord = [&](const std::filesystem::path& path,
                                const std::string& text)
            {
                const auto result = fileSystem_.writeTextFile(path, text);

                if (!result.ok)
                {
                    throw std::runtime_error(
                        "Could not write '" + path.string() + "': " + result.error);
                }
            };

            // Generate the sorted full manifest.
            std::string manifest;

            for (const auto& path : allFiles)
            {
                manifest += path + "\n";
            }

            // Save commit records.
            writeRecord(commitPath / "parent.txt", parentId);
            writeRecord(commitPath / "message.txt", message);
            writeRecord(commitPath / "time.txt", timeText.str());
            writeRecord(commitPath / "index.txt", manifest);

            // Write the next ID inside the directory this save owns. Replacing
            // the counter leaves any other hard links pointing to the old bytes.
            const auto replacement = commitPath / "next-id.tmp";
            writeRecord(replacement, followingId + "\n");
            std::filesystem::rename(replacement, counterPath, error);
            if (error)
            {
                throw std::runtime_error("Could not replace '" + counterPath.string()
                                         + "': " + error.message());
            }
        }
        catch (...)
        {
            std::error_code cleanupError;
            std::filesystem::remove_all(commitPath, cleanupError);
            if (cleanupError)
            {
                throw std::runtime_error(
                    "Could not clean up after failed commit: " + cleanupError.message());
            }
            throw;
        }

        // HEAD, root index and staged files belong to the manager.
        return nextId;
    }
}
