#include "CommitStore.hpp"
#include "CommitMetadata.hpp"

#include <filesystem>
#include <initializer_list>
#include <stdexcept>
#include <unordered_set>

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
                throw std::runtime_error("cannot read saved manifest: '" + path.string()
                                         + "' is a symbolic link");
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
                throw std::runtime_error("invalid entry at line " + std::to_string(i + 1)
                                         + " in '" + manifest.string() + "': " + error.what());
            }

            if (i > 0 && entries[i - 1] >= entry)
            {
                throw std::runtime_error("saved manifest '" + manifest.string()
                                         + "' must be sorted and contain no duplicate paths");
            }
        }
        return entries;
    }
}
