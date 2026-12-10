#include "MiniGitManager.hpp"
#include "TestDirectory.hpp"

#include <exception>
#include <filesystem>
#include <iostream>
#include <map>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <system_error>

namespace
{

using minigit::FileSystem;
using minigit::MiniGitManager;
using minigit::RepositoryPaths;

static_assert(std::is_constructible_v<MiniGitManager,
                                     const RepositoryPaths&, const FileSystem&>,
              "named dependencies must remain usable");
static_assert(!std::is_constructible_v<MiniGitManager, RepositoryPaths, const FileSystem&>
                  && !std::is_constructible_v<MiniGitManager, const RepositoryPaths&, FileSystem>
                  && !std::is_constructible_v<MiniGitManager, RepositoryPaths, FileSystem>,
              "temporary dependencies must be rejected");
static_assert(!std::is_constructible_v<MiniGitManager, const RepositoryPaths, const FileSystem&>
                  && !std::is_constructible_v<MiniGitManager, const RepositoryPaths&, const FileSystem>
                  && !std::is_constructible_v<MiniGitManager, const RepositoryPaths, const FileSystem>,
              "const temporary dependencies must also be rejected");

bool check(bool condition, const std::string& message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

bool checkConstruction(const std::filesystem::path& root)
{
    const minigit::FileSystem fileSystem;
    const auto normalRoot = root / "repo";
    const auto nestedRoot = root / "course" / "team" / "repo";

    for (const auto& projectRoot : {normalRoot, nestedRoot})
    {
        const minigit::RepositoryPaths paths(projectRoot);
        const minigit::MiniGitManager manager(paths, fileSystem);
        (void)manager;
    }

    if (!check(std::filesystem::is_empty(root),
               "constructing managers for missing roots must create nothing"))
    {
        return false;
    }

    const auto existingRoot = root / "existing";
    const minigit::RepositoryPaths paths(existingRoot);
    const auto head = paths.headFile();
    const auto workingFile = existingRoot / "notes.txt";
    if (!check(fileSystem.writeTextFile(head, "7").ok,
               "could not create HEAD fixture")
        || !check(fileSystem.writeTextFile(workingFile, "keep this text\n").ok,
                  "could not create working-file fixture"))
    {
        return false;
    }

    // This deliberately incomplete metadata is for constructor testing only.
    // Validation belongs to init; construction must leave it alone.
    const minigit::MiniGitManager manager(paths, fileSystem);
    (void)manager;

    const auto storedHead = fileSystem.readTextFile(head);
    const auto storedWorkingFile = fileSystem.readTextFile(workingFile);
    return check(storedHead.ok && storedHead.text == "7",
                 "construction must preserve existing HEAD contents")
        && check(storedWorkingFile.ok && storedWorkingFile.text == "keep this text\n",
                 "construction must preserve working files")
        && check(!std::filesystem::exists(paths.indexFile())
                     && !std::filesystem::exists(paths.metadataRoot() / "stage")
                     && !std::filesystem::exists(paths.metadataRoot() / "commits")
                     && !std::filesystem::exists(paths.metadataRoot() / "next-id.txt"),
                 "construction must not initialize or repair repository metadata");
}

//MG2: init()
namespace fs = std::filesystem;

// Redirect std::cout while init() prints, and restore it even if init throws.
class CoutCapture
{
public:
    CoutCapture() : previous_(std::cout.rdbuf(buffer_.rdbuf())) {}
    ~CoutCapture() { std::cout.rdbuf(previous_); }
    CoutCapture(const CoutCapture&) = delete;
    CoutCapture& operator=(const CoutCapture&) = delete;
    std::string text() const { return buffer_.str(); }

private:
    std::ostringstream buffer_;
    std::streambuf* previous_;
};

// Record every entry under root (without following links) and each file's
// bytes, so a test can prove that init changed nothing at all.
std::map<std::string, std::string> snapshot(const fs::path& root)
{
    std::map<std::string, std::string> entries;
    const minigit::FileSystem fileSystem;
    const auto rootStatus = fs::symlink_status(root);
    if (!fs::is_directory(rootStatus))
    {
        const auto file = fileSystem.readTextFile(root);
        entries["."] = file.ok ? "file:" + file.text : "other";
        return entries;
    }
    for (const auto& entry : fs::recursive_directory_iterator(root))
    {
        const auto relative = fs::relative(entry.path(), root).generic_string();
        const auto status = entry.symlink_status();
        if (fs::is_symlink(status))
        {
            entries[relative] = "link";
        }
        else if (fs::is_directory(status))
        {
            entries[relative] = "dir";
        }
        else
        {
            const auto file = fileSystem.readTextFile(entry.path());
            entries[relative] = file.ok ? "file:" + file.text : "unreadable";
        }
    }
    return entries;
}

bool fileHas(const fs::path& path, const std::string& expected)
{
    const auto file = minigit::FileSystem().readTextFile(path);
    return fs::is_regular_file(fs::symlink_status(path)) && file.ok
        && file.text == expected;
}

// Run init and report whether it threw. The exception message must be useful,
// because the CLI prints it after "Error: ".
bool initThrows(minigit::MiniGitManager& manager, std::string& message)
{
    CoutCapture capture;
    try
    {
        manager.init();
    }
    catch (const std::exception& failure)
    {
        message = failure.what();
        return true;
    }
    return false;
}

bool addThrows(minigit::MiniGitManager& manager,
               const std::string& argument,
               std::string& message)
{
    CoutCapture capture;
    try
    {
        manager.add(argument);
    }
    catch (const std::exception& failure)
    {
        message = failure.what();
        return true;
    }
    return false;
}

bool checkAddedFiles(const fs::path& root)
{
    const minigit::FileSystem fileSystem;
    const auto projectRoot = root / "add-success";
    const minigit::RepositoryPaths paths(projectRoot);
    minigit::MiniGitManager manager(paths, fileSystem);
    {
        CoutCapture capture;
        manager.init();
    }
    const auto headBefore = snapshot(paths.headFile());
    const auto nextIdBefore = snapshot(paths.metadataRoot() / "next-id.txt");
    const auto commitsBefore = snapshot(paths.metadataRoot() / "commits");

    const auto workingFile = projectRoot / "zeta.txt";
    if (!check(fileSystem.writeTextFile(workingFile, "first bytes").ok,
               "could not create add fixture"))
    {
        return false;
    }

    std::string output;
    {
        CoutCapture capture;
        manager.add("zeta.txt");
        output = capture.text();
    }
    if (!check(output.find("Added zeta.txt") != std::string::npos,
               "adding a file must print Added")
        || !check(fileHas(paths.stageFile("zeta.txt"), "first bytes"),
                  "the staged file must contain the working bytes")
        || !check(fileHas(paths.indexFile(), "zeta.txt\n"),
                  "the index must contain the added path"))
    {
        return false;
    }

    {
        CoutCapture capture;
        manager.add("zeta.txt");
    }
    if (!check(fileHas(paths.stageFile("zeta.txt"), "first bytes"),
               "adding the same file again must preserve its staged bytes")
        || !check(fileHas(paths.indexFile(), "zeta.txt\n"),
                  "adding the same file again must not duplicate the index entry"))
    {
        return false;
    }

    const auto linkedStageFile = projectRoot / "linked-stage.txt";
    std::error_code linkError;
    fs::create_hard_link(paths.stageFile("zeta.txt"), linkedStageFile, linkError);
    if (!check(!linkError, "could not create staged-file hard-link fixture: "
                               + linkError.message()))
    {
        return false;
    }

    if (!check(fileSystem.writeTextFile(workingFile, "changed bytes").ok,
               "could not update add fixture"))
    {
        return false;
    }
    {
        CoutCapture capture;
        manager.add("zeta.txt");
    }
    if (!check(fileHas(paths.stageFile("zeta.txt"), "changed bytes"),
               "adding a changed file must replace the staged bytes")
        || !check(fileHas(linkedStageFile, "first bytes"),
                  "replacing staged bytes must not modify another hard link")
        || !check(fileHas(paths.indexFile(), "zeta.txt\n"),
                  "adding a changed file must keep one index entry"))
    {
        return false;
    }

    if (!check(fileSystem.writeTextFile(projectRoot / "src" / "main.cpp", "nested bytes").ok,
               "could not create nested add fixture"))
    {
        return false;
    }
    {
        CoutCapture capture;
        manager.add("src/main.cpp");
    }
    return check(fileHas(paths.stageFile("src/main.cpp"), "nested bytes"),
                 "a nested file must be staged at the same relative path")
        && check(fileHas(paths.indexFile(), "src/main.cpp\nzeta.txt\n"),
                 "index entries must use forward slashes and remain sorted")
        && check(snapshot(paths.headFile()) == headBefore
                     && snapshot(paths.metadataRoot() / "next-id.txt") == nextIdBefore
                     && snapshot(paths.metadataRoot() / "commits") == commitsBefore,
                 "add must not change HEAD, next-id.txt, or commits");
}

template <typename Setup>
bool checkAddFailure(const fs::path& root,
                     const std::string& name,
                     const std::string& argument,
                     Setup setup,
                     bool initialized = true)
{
    const minigit::FileSystem fileSystem;
    const auto projectRoot = root / ("add-error-" + name);
    if (!check(fs::create_directory(projectRoot),
               "could not create project for add error case: " + name))
    {
        return false;
    }
    const minigit::RepositoryPaths paths(projectRoot);
    minigit::MiniGitManager manager(paths, fileSystem);
    if (initialized)
    {
        CoutCapture capture;
        manager.init();
    }
    if (!setup(projectRoot, paths, fileSystem))
    {
        return check(false, "could not create add error fixture: " + name);
    }

    const auto stageBefore = snapshot(paths.metadataRoot() / "stage");
    const auto indexBefore = snapshot(paths.indexFile());
    const auto headBefore = snapshot(paths.headFile());
    const auto nextIdBefore = snapshot(paths.metadataRoot() / "next-id.txt");
    const auto commitsBefore = snapshot(paths.metadataRoot() / "commits");
    std::string message;
    const bool threw = addThrows(manager, argument, message);
    return check(threw, "add must reject invalid input: " + name)
        && check(snapshot(paths.metadataRoot() / "stage") == stageBefore
                     && snapshot(paths.indexFile()) == indexBefore,
                 "failed add must leave stage and index unchanged: " + name)
        && check(snapshot(paths.headFile()) == headBefore
                     && snapshot(paths.metadataRoot() / "next-id.txt") == nextIdBefore
                     && snapshot(paths.metadataRoot() / "commits") == commitsBefore,
                 "failed add must not change HEAD, next-id.txt, or commits: " + name)
        && check(initialized || !fs::exists(paths.metadataRoot()),
                 "add without a repository must not create .minigit");
}

bool checkAddFailures(const fs::path& root)
{
    const auto noSetup = [](const fs::path&, const RepositoryPaths&, const FileSystem&) {
        return true;
    };
    const auto emptySetup = [](const fs::path&, const RepositoryPaths&, const FileSystem&) {
        return true;
    };
    const auto missingSetup = [](const fs::path&, const RepositoryPaths&, const FileSystem&) {
        return true;
    };
    const auto folderSetup = [](const fs::path& projectRoot,
                                const RepositoryPaths&,
                                const FileSystem&) {
        return fs::create_directory(projectRoot / "folder");
    };
    const auto outsideSetup = [](const fs::path&, const RepositoryPaths&, const FileSystem&) {
        return true;
    };
    const auto absoluteSetup = [](const fs::path& projectRoot,
                                  const RepositoryPaths&,
                                  const FileSystem& fileSystem) {
        return fileSystem.writeTextFile(projectRoot / "absolute.txt", "outside path").ok;
    };
    const auto metadataSetup = [](const fs::path&, const RepositoryPaths&, const FileSystem&) {
        return true;
    };
    const auto unreadableIndexSetup = [](const fs::path&,
                                         const RepositoryPaths& paths,
                                         const FileSystem&) {
        std::error_code error;
        return fs::remove(paths.indexFile(), error) && !error
        && fs::create_directory(paths.indexFile());
    };
        const auto emptyIndexEntrySetup = [](const fs::path& projectRoot,
                                         const RepositoryPaths& paths,
                                         const FileSystem& fileSystem) {
        return fileSystem.writeTextFile(paths.indexFile(), "a.txt\n\nb.txt\n").ok
            && fileSystem.writeTextFile(projectRoot / "file.txt", "new bytes").ok;
    };
    const auto lineBreakSetup = [](const fs::path&, const RepositoryPaths&, const FileSystem&) {
        return true;
    };

    bool passed = true;
    passed = checkAddFailure(root, "no-repository", "file.txt", noSetup, false) && passed;
    passed = checkAddFailure(root, "empty-argument", "", emptySetup) && passed;
    passed = checkAddFailure(root, "missing-file", "missing.txt", missingSetup) && passed;
    passed = checkAddFailure(root, "folder", "folder", folderSetup) && passed;
    passed = checkAddFailure(root, "outside", "../outside.txt", outsideSetup) && passed;
    passed = checkAddFailure(root, "absolute", (root / "absolute-target.txt").string(),
                             absoluteSetup) && passed;
    passed = checkAddFailure(root, "metadata-path", ".minigit/HEAD", metadataSetup) && passed;
    passed = checkAddFailure(root, "unreadable-index", "file.txt", unreadableIndexSetup) && passed;
    passed = checkAddFailure(root, "empty-index-entry", "file.txt", emptyIndexEntrySetup) && passed;
    passed = checkAddFailure(root, "line-break", "bad\nname.txt", lineBreakSetup) && passed;
    return passed;
}

// Regression: a staged name spelled like a scratch name, in any letter case,
// must not collide with the scratch directory.
bool checkAddScratchNamedFile(const fs::path& root,
                              const std::string& name,
                              const std::string& projectName)
{
    const minigit::FileSystem fileSystem;
    const auto projectRoot = root / projectName;
    const minigit::RepositoryPaths paths(projectRoot);
    minigit::MiniGitManager manager(paths, fileSystem);
    {
        CoutCapture capture;
        manager.init();
    }
    if (!check(fileSystem.writeTextFile(projectRoot / name, "scratch-named bytes").ok,
               "could not create scratch-named fixture"))
    {
        return false;
    }
    std::string message;
    return check(!addThrows(manager, name, message),
                 "adding " + name + " to an empty stage must succeed: " + message)
        && check(fileHas(paths.stageFile(name), "scratch-named bytes"),
                 "the scratch-named file must be staged as a regular file")
        && check(fileHas(paths.indexFile(), name + "\n"),
                 "the index must list the scratch-named file");
}

bool checkLog(const fs::path& root)
{
    const FileSystem files;
    const RepositoryPaths paths(root);
    MiniGitManager manager(paths, files);
    fs::create_directory(root);

    const auto expectError = [&](const std::string& diagnostic) {
        const auto before = snapshot(root);
        CoutCapture capture;
        try
        {
            manager.log();
        }
        catch (const std::exception& error)
        {
            return check(std::string(error.what()).find(diagnostic) != std::string::npos,
                         "log error must mention " + diagnostic)
                && check(capture.text().empty(), "invalid history must not be displayed")
                && check(snapshot(root) == before, "failed log must not change repository contents");
        }
        return check(false, "log must fail when " + diagnostic + " is missing or damaged");
    };
    const auto expectOutput = [&](const std::string& expected) {
        const auto before = snapshot(root);
        CoutCapture capture;
        manager.log();
        return check(capture.text() == expected, "log must display the exact expected output")
            && check(snapshot(root) == before, "log must not change repository contents");
    };
    const auto write = [&](const fs::path& path, const std::string& bytes) {
        const auto result = files.writeTextFile(path, bytes);
        if (!result.ok)
        {
            throw std::runtime_error(result.error);
        }
    };

    bool passed = expectError(".minigit");
    {
        CoutCapture capture;
        manager.init();
    }
    write(paths.indexFile(), "notes.txt\n");
    write(paths.stageFile("notes.txt"), "staged notes");
    write(root / "notes.txt", "working notes");
    passed = expectOutput("No commits yet\n") && passed;

    const auto first = paths.commitDirectory("1");
    write(first / "parent.txt", "");
    write(first / "time.txt", "2026-12-05T08:30:00Z\n");
    write(first / "message.txt", "first");
    write(first / "index.txt", "notes.txt\n");
    write(paths.committedFile("1", "notes.txt"), "saved notes");
    write(paths.headFile(), "1");
    write(paths.metadataRoot() / "next-id.txt", "2\n");
    const std::string firstOutput =
        "Commit: 1\nParent: none\nTime: 2026-12-05T08:30:00Z\nMessage: first\n";
    passed = expectOutput(firstOutput) && passed;

    const auto latest = paths.commitDirectory("5");
    write(latest / "parent.txt", "1\r\n");
    write(latest / "time.txt", "2026-12-06T21:30:00Z\r\n");
    write(latest / "message.txt", "  latest\nextra line  \n");
    write(paths.commitDirectory("3") / "message.txt", "unreachable");
    write(paths.headFile(), "5\r\n");
    write(paths.metadataRoot() / "next-id.txt", "6\n");
    const std::string latestOutput =
        "Commit: 5\nParent: 1\nTime: 2026-12-06T21:30:00Z\nMessage:   latest\nextra line  \n";
    passed = expectOutput(latestOutput + "\n" + firstOutput) && passed;

    fs::remove(first / "time.txt");
    passed = expectError("time.txt") && passed;
    write(first / "time.txt", "invalid");
    passed = expectError("time.txt") && passed;
    fs::remove(paths.headFile());
    return expectError("HEAD") && passed;
}

bool checkFreshInit(const fs::path& root)
{
    const minigit::FileSystem fileSystem;
    const auto projectRoot = root / "fresh";
    if (!check(fs::create_directory(projectRoot), "could not create fresh project"))
    {
        return false;
    }
    const minigit::RepositoryPaths paths(projectRoot);
    minigit::MiniGitManager manager(paths, fileSystem);

    std::string output;
    {
        CoutCapture capture;
        manager.init();
        output = capture.text();
    }

    const auto metadata = projectRoot / ".minigit";
    const std::map<std::string, std::string> expected{
        {"HEAD", "file:"},
        {"commits", "dir"},
        {"index.txt", "file:"},
        {"next-id.txt", "file:1\n"},
        {"stage", "dir"},
    };

    return check(fs::is_directory(fs::symlink_status(metadata)),
                 "init must create .minigit/ in the project root")
        && check(fs::is_directory(fs::symlink_status(metadata / "stage")),
                 "init must create .minigit/stage/")
        && check(fs::is_directory(fs::symlink_status(metadata / "commits")),
                 "init must create .minigit/commits/")
        && check(fileHas(paths.headFile(), ""), "HEAD must exist and be empty")
        && check(fileHas(paths.indexFile(), ""), "index.txt must exist and be empty")
        && check(fileHas(metadata / "next-id.txt", "1\n"),
                 "next-id.txt must contain the first commit ID 1")
        && check(snapshot(metadata) == expected,
                 "init must create exactly the documented layout")
        && check(snapshot(projectRoot).size() == expected.size() + 1,
                 "init must not create anything outside .minigit/")
        && check(output.find("Initialized empty MiniGit repository") != std::string::npos,
                 "a new repository must print a success message");
}

bool checkRepeatedInit(const fs::path& root)
{
    const minigit::FileSystem fileSystem;
    const auto projectRoot = root / "repeated";
    const minigit::RepositoryPaths paths(projectRoot);
    minigit::MiniGitManager manager(paths, fileSystem);

    // First run on an untouched layout: the second run must change nothing.
    {
        CoutCapture capture;
        manager.init();
    }
    const auto untouched = snapshot(projectRoot);
    std::string output;
    {
        CoutCapture capture;
        manager.init();
        output = capture.text();
    }
    if (!check(snapshot(projectRoot) == untouched,
               "a second init must leave a fresh layout unchanged")
        || !check(output.find("already initialized") != std::string::npos,
                  "a repeated init must print an already-initialized message"))
    {
        return false;
    }

    // Simulate later work: selections, staged copies, a saved commit, a working
    // file and an extra file. Repeated init must preserve every byte of it.
    const auto metadata = paths.metadataRoot();
    const bool fixtures =
        fileSystem.writeTextFile(paths.indexFile(), "notes.txt\nsrc/main.cpp\n").ok
        && fileSystem.writeTextFile(paths.stageFile("notes.txt"), "staged notes\n").ok
        && fileSystem.writeTextFile(paths.stageFile("src/main.cpp"), "int main() {}\n").ok
        && fileSystem.writeTextFile(paths.committedFile("1", "notes.txt"), "old notes\n").ok
        && fileSystem.writeTextFile(paths.commitDirectory("1") / "message.txt", "first\n").ok
        && fileSystem.writeTextFile(paths.commitDirectory("1") / "parent.txt", "").ok
        && fileSystem.writeTextFile(paths.headFile(), "1").ok
        && fileSystem.writeTextFile(metadata / "next-id.txt", "2\n").ok
        && fileSystem.writeTextFile(metadata / "extra.txt", "keep me\n").ok
        && fileSystem.writeTextFile(projectRoot / "notes.txt", "working notes\n").ok;
    if (!check(fixtures, "could not create repository fixtures"))
    {
        return false;
    }

    const auto before = snapshot(projectRoot);
    {
        CoutCapture capture;
        manager.init();
    }
    return check(snapshot(projectRoot) == before,
                 "repeated init must not overwrite or delete existing data");
}

bool checkCrlfMetadataIsValid(const fs::path& root)
{
    // Readers accept CRLF and a missing final newline.
    const minigit::FileSystem fileSystem;
    const auto projectRoot = root / "crlf";
    const minigit::RepositoryPaths paths(projectRoot);
    minigit::MiniGitManager manager(paths, fileSystem);
    {
        CoutCapture capture;
        manager.init();
    }
    if (!check(fileSystem.writeTextFile(paths.headFile(), "9\r\n").ok
                   && fileSystem.writeTextFile(paths.metadataRoot() / "next-id.txt", "10").ok,
               "could not create CRLF fixtures"))
    {
        return false;
    }
    const auto before = snapshot(projectRoot);
    std::string message;
    return check(!initThrows(manager, message),
                 "CRLF HEAD and next-id without a final newline must be valid: " + message)
        && check(snapshot(projectRoot) == before, "valid CRLF metadata must be preserved");
}

bool checkMinigitFile(const fs::path& root)
{
    const minigit::FileSystem fileSystem;
    const auto projectRoot = root / "ordinary-file";
    const minigit::RepositoryPaths paths(projectRoot);
    if (!check(fileSystem.writeTextFile(paths.metadataRoot(), "not a repository\n").ok,
               "could not create .minigit file fixture"))
    {
        return false;
    }

    const auto before = snapshot(projectRoot);
    minigit::MiniGitManager manager(paths, fileSystem);
    std::string message;
    return check(initThrows(manager, message),
                 "init must report an error when .minigit is an ordinary file")
        && check(message.find(".minigit") != std::string::npos,
                 "the error must name .minigit")
        && check(snapshot(projectRoot) == before
                     && fileHas(paths.metadataRoot(), "not a repository\n"),
                 "init must not overwrite an ordinary .minigit file");
}

// Each case starts from a valid layout, damages one thing, and expects init to
// throw without repairing or removing anything.
template <typename Damage>
bool checkDamaged(const fs::path& root, const std::string& name, Damage damage)
{
    const minigit::FileSystem fileSystem;
    const auto projectRoot = root / ("damaged-" + name);
    const minigit::RepositoryPaths paths(projectRoot);
    minigit::MiniGitManager manager(paths, fileSystem);
    {
        CoutCapture capture;
        manager.init();
    }
    if (!damage(paths))
    {
        std::cout << "Skipped damaged-repository case (fixture unavailable): " << name << '\n';
        return true;
    }

    const auto before = snapshot(projectRoot);
    std::string message;
    return check(initThrows(manager, message), "init must reject damaged metadata: " + name)
        && check(message.find("damaged MiniGit repository:") != std::string::npos
                     && message.find(paths.metadataRoot().string()) != std::string::npos,
                 "the damaged-repository error must describe and locate the problem")
        && check(snapshot(projectRoot) == before,
                 "init must not repair or remove damaged metadata: " + name);
}

bool checkDamagedRepositories(const fs::path& root)
{
    const minigit::FileSystem fileSystem;
    auto remove = [](const fs::path& path) { return fs::remove(path); };
    auto write = [&](const fs::path& path, const std::string& text) {
        return fileSystem.writeTextFile(path, text).ok;
    };

    bool passed = true;
    passed = checkDamaged(root, "missing-head",
                          [&](const minigit::RepositoryPaths& p) { return remove(p.headFile()); })
        && passed;
    passed = checkDamaged(root, "missing-index",
                          [&](const minigit::RepositoryPaths& p) { return remove(p.indexFile()); })
        && passed;
    passed = checkDamaged(root, "missing-next-id", [&](const minigit::RepositoryPaths& p) {
                 return remove(p.metadataRoot() / "next-id.txt");
             })
        && passed;
    passed = checkDamaged(root, "missing-stage", [&](const minigit::RepositoryPaths& p) {
                 return remove(p.metadataRoot() / "stage");
             })
        && passed;
    passed = checkDamaged(root, "missing-commits", [&](const minigit::RepositoryPaths& p) {
                 return remove(p.metadataRoot() / "commits");
             })
        && passed;
    passed = checkDamaged(root, "stage-is-file", [&](const minigit::RepositoryPaths& p) {
                 const auto stage = p.metadataRoot() / "stage";
                 return remove(stage) && write(stage, "");
             })
        && passed;
    passed = checkDamaged(root, "index-is-directory", [&](const minigit::RepositoryPaths& p) {
                 return remove(p.indexFile()) && fs::create_directory(p.indexFile());
             })
        && passed;
    passed = checkDamaged(root, "head-not-a-number", [&](const minigit::RepositoryPaths& p) {
                 return write(p.headFile(), "abc");
             })
        && passed;
    passed = checkDamaged(root, "head-leading-zero", [&](const minigit::RepositoryPaths& p) {
                 return write(p.headFile(), "01");
             })
        && passed;
    passed = checkDamaged(root, "head-only-lf", [&](const minigit::RepositoryPaths& p) {
                 return write(p.headFile(), "\n");
             })
        && passed;
    passed = checkDamaged(root, "head-only-crlf", [&](const minigit::RepositoryPaths& p) {
                 return write(p.headFile(), "\r\n");
             })
        && passed;
    passed = checkDamaged(root, "next-id-zero", [&](const minigit::RepositoryPaths& p) {
                 return write(p.metadataRoot() / "next-id.txt", "0\n");
             })
        && passed;
    passed = checkDamaged(root, "next-id-empty", [&](const minigit::RepositoryPaths& p) {
                 return write(p.metadataRoot() / "next-id.txt", "");
             })
        && passed;
    passed = checkDamaged(root, "next-id-two-lines", [&](const minigit::RepositoryPaths& p) {
                 return write(p.metadataRoot() / "next-id.txt", "1\n2\n");
             })
        && passed;
    passed = checkDamaged(root, "next-id-not-after-head", [&](const minigit::RepositoryPaths& p) {
                 return write(p.headFile(), "5") && write(p.metadataRoot() / "next-id.txt", "5\n");
             })
        && passed;
    passed = checkDamaged(root, "stage-is-link", [&](const minigit::RepositoryPaths& p) {
                 // Windows runners may not allow creating links; skip there.
                 const auto stage = p.metadataRoot() / "stage";
                 const auto target = p.projectRoot() / "elsewhere";
                 std::error_code error;
                 fs::create_directory(target, error);
                 if (error || !remove(stage))
                 {
                     return false;
                 }
                 fs::create_directory_symlink(target, stage, error);
                 if (error)
                 {
                     fs::create_directory(stage); // restore so the case is skipped cleanly
                     return false;
                 }
                 return true;
             })
        && passed;
    return passed;
}

bool checkCommittedFiles(const fs::path& root)
{
    const FileSystem files;
    const RepositoryPaths paths(root);
    MiniGitManager manager(paths, files);
    CoutCapture output;
    manager.init();

    const auto working = root / "docs" / "notes.txt";
    const auto otherStaged = paths.stageFile("unselected.txt");
    const std::string stagedText = "staged bytes\r\n";
    if (!check(files.writeTextFile(working, stagedText).ok
                   && files.writeTextFile(root / "keep.txt", "carried forward").ok
                   && files.writeTextFile(otherStaged, "unselected bytes").ok,
               "could not create first commit fixtures"))
    {
        return false;
    }
    manager.add("keep.txt");
    manager.add("docs/notes.txt");
    if (!check(files.writeTextFile(working, "unstaged edit").ok,
               "could not edit the working file after staging"))
    {
        return false;
    }
    manager.commit("first message\n");

    const auto first = paths.commitDirectory("1");
    const auto nextId = paths.metadataRoot() / "next-id.txt";
    const auto timestamp = files.readTextFile(first / "time.txt");
    const std::regex utc("[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z\n");
    if (!check(output.text().find("Committed 1\n") != std::string::npos
                   && fileHas(paths.headFile(), "1") && fileHas(nextId, "2\n"),
               "first commit must print its ID, update HEAD and advance the counter")
        || !check(fileHas(first / "parent.txt", "")
                      && fileHas(first / "message.txt", "first message\n")
                      && fileHas(first / "index.txt", "docs/notes.txt\nkeep.txt\n")
                      && timestamp.ok && std::regex_match(timestamp.text, utc),
                  "first commit must write the four snapshot records")
        || !check(fileHas(paths.committedFile("1", "docs/notes.txt"), stagedText)
                      && fileHas(paths.committedFile("1", "keep.txt"), "carried forward")
                      && fileHas(working, "unstaged edit"),
                  "the first snapshot must use staged bytes and preserve working files")
        || !check(fileHas(paths.indexFile(), "") && fileHas(otherStaged, "unselected bytes")
                      && !fs::exists(paths.stageFile("docs/notes.txt"))
                      && !fs::exists(paths.stageFile("keep.txt")),
                  "cleanup must empty the index and remove only committed staged files"))
    {
        return false;
    }

    const auto previous = snapshot(first);
    if (!check(files.writeTextFile(paths.stageFile("docs/notes.txt"), stagedText).ok
                   && files.writeTextFile(paths.indexFile(), "docs/notes.txt\n").ok,
               "could not stage identical bytes for the next commit"))
    {
        return false;
    }
    manager.commit("same staged bytes");
    const auto second = paths.commitDirectory("2");
    return check(output.text().find("Committed 2\n") != std::string::npos
                     && fileHas(paths.headFile(), "2") && fileHas(nextId, "3\n"),
                 "a nonempty selection must create another commit even when bytes match")
        && check(fileHas(second / "parent.txt", "1")
                     && fileHas(second / "message.txt", "same staged bytes")
                     && fileHas(second / "index.txt", "docs/notes.txt\nkeep.txt\n")
                     && fileHas(paths.committedFile("2", "docs/notes.txt"), stagedText)
                     && fileHas(paths.committedFile("2", "keep.txt"), "carried forward")
                     && snapshot(first) == previous,
                 "later commits must carry forward unchanged files and preserve earlier snapshots")
        && check(fileHas(paths.indexFile(), "") && fileHas(working, "unstaged edit")
                     && !fs::exists(paths.stageFile("docs/notes.txt")),
                 "successful later commits must clear the selection and preserve the working file");
}

bool checkCommitPreservesIndexHardLinks(const fs::path& root)
{
    const FileSystem files;
    const RepositoryPaths paths(root);
    MiniGitManager manager(paths, files);
    CoutCapture output;
    manager.init();

    const auto index = paths.indexFile();
    const auto selected = paths.stageFile("notes.txt");
    const auto workingLink = root / "working-link.txt";
    const auto unselectedLink = paths.stageFile("unselected-link.txt");
    const std::string selection = "notes.txt\n";
    if (!check(files.writeTextFile(index, selection).ok
                   && files.writeTextFile(selected, "staged contents").ok,
               "could not create hard-linked index fixtures"))
    {
        return false;
    }
    fs::create_hard_link(index, workingLink);
    fs::create_hard_link(index, unselectedLink);

    manager.commit("preserve index links");

    return check(fileHas(workingLink, selection) && fileHas(unselectedLink, selection)
                     && fs::equivalent(workingLink, unselectedLink),
                 "committing must preserve working and unselected staged files hard-linked to the index")
        && check(fileHas(index, "") && !fs::equivalent(index, workingLink),
                 "commit must replace the index with a fresh empty file")
        && check(fileHas(paths.headFile(), "1") && !fs::exists(selected)
                     && fileHas(paths.committedFile("1", "notes.txt"), "staged contents")
                     && output.text().find("Committed 1\n") != std::string::npos,
                 "hard-linked index cleanup must still complete the commit");
}

bool commitThrows(MiniGitManager& manager, const std::string& message,
                  const std::string& expectedError)
{
    CoutCapture output;
    try
    {
        manager.commit(message);
    }
    catch (const std::runtime_error& error)
    {
        return check(std::string(error.what()).find(expectedError) != std::string::npos,
                     "commit error did not identify the failed phase: " + std::string(error.what()))
            && check(output.text().empty(), "a failed commit must not print success");
    }
    return check(false, "commit should have failed with: " + expectedError);
}

bool checkCommitFailures(const fs::path& root)
{
    const FileSystem files;
    const RepositoryPaths paths(root);
    MiniGitManager manager(paths, files);
    fs::create_directory(root);

    const auto expectUnchanged = [&](const std::string& message, const std::string& error) {
        const auto before = snapshot(root);
        return commitThrows(manager, message, error)
            && check(snapshot(root) == before, "failed commit changed files: " + error);
    };
    if (!expectUnchanged("message", ".minigit"))
    {
        return false;
    }
    {
        CoutCapture output;
        manager.init();
    }

    return expectUnchanged("message", "Nothing to commit")
        && check(files.writeTextFile(paths.indexFile(), "notes.txt\n").ok,
                 "could not select notes.txt")
        && expectUnchanged(" \t\n", "Commit message cannot be empty")
        && expectUnchanged("message", "staged file is missing or invalid")
        && check(files.writeTextFile(paths.stageFile("notes.txt"), "staged").ok
                     && files.writeTextFile(paths.indexFile(), "../notes.txt\n").ok,
                 "could not create unsafe-entry fixture")
        && expectUnchanged("message", "stay inside the project")
        && check(files.writeTextFile(paths.indexFile(), "notes.txt\n").ok
                     && files.writeTextFile(paths.headFile(), "\n").ok,
                 "could not create damaged HEAD fixture")
        && expectUnchanged("message", "damaged MiniGit repository")
        && check(files.writeTextFile(paths.headFile(), "").ok
                     && fs::create_directory(paths.commitDirectory("1")),
                 "could not occupy the next commit directory")
        && expectUnchanged("message", "Could not save commit");
}

bool checkCommitUpdateFailures(const fs::path& root)
{
    const FileSystem files;
    const RepositoryPaths headFailure(root / "commit-head-error");
    const RepositoryPaths stageFailure(root / "commit-stage-error");
    const auto initialize = [&](MiniGitManager& manager, const RepositoryPaths& paths) {
        CoutCapture output;
        manager.init();
        return check(files.writeTextFile(paths.indexFile(), "notes.txt\n").ok,
                     "could not create selection for post-save failure");
    };

    MiniGitManager first(headFailure, files);
    if (!initialize(first, headFailure)
        || !check(files.writeTextFile(headFailure.stageFile("notes.txt"), "staged").ok,
                  "could not create staged file for HEAD failure"))
    {
        return false;
    }
    // Exhaust the existing HEAD writer's scratch names without blocking the save.
    for (int attempt = 0; attempt < 100; ++attempt)
    {
        fs::create_directory(headFailure.metadataRoot()
                             / (".minigit-head-update-" + std::to_string(attempt)));
    }
    if (!commitThrows(first, "message", "Saved commit 1 but could not update HEAD")
        || !check(fileHas(headFailure.headFile(), "")
                      && fileHas(headFailure.indexFile(), "notes.txt\n")
                      && fileHas(headFailure.stageFile("notes.txt"), "staged")
                      && fileHas(headFailure.committedFile("1", "notes.txt"), "staged")
                      && fileHas(headFailure.metadataRoot() / "next-id.txt", "2\n"),
                  "HEAD failure must preserve selections and the saved snapshot"))
    {
        return false;
    }

    MiniGitManager second(stageFailure, files);
    if (!initialize(second, stageFailure))
    {
        return false;
    }
    // clearStage refuses to delete a file equivalent to the root index.
    fs::create_hard_link(stageFailure.indexFile(), stageFailure.stageFile("notes.txt"));
    return commitThrows(second, "message", "HEAD now points to commit 1 but stage cleanup failed")
        && check(fileHas(stageFailure.headFile(), "1")
                     && fileHas(stageFailure.committedFile("1", "notes.txt"), "notes.txt\n")
                     && fileHas(stageFailure.stageFile("notes.txt"), "notes.txt\n")
                     && fileHas(stageFailure.indexFile(), "notes.txt\n"),
                 "stage failure must report the advanced HEAD and leave the index intact");
}

bool checkCommitIndexCleanupFailure(const fs::path& root)
{
    const FileSystem files;
    const RepositoryPaths paths(root);
    MiniGitManager manager(paths, files);
    {
        CoutCapture output;
        manager.init();
    }
    if (!check(files.writeTextFile(paths.indexFile(), "notes.txt\n").ok
                   && files.writeTextFile(paths.stageFile("notes.txt"), "staged").ok,
               "could not create index replacement failure fixture"))
    {
        return false;
    }

    // Block index replacement without blocking snapshot creation or the HEAD update.
    for (int attempt = 0; attempt < 100; ++attempt)
    {
        fs::create_directory(paths.metadataRoot()
                             / (".minigit-index-clear-" + std::to_string(attempt)));
    }
    const auto occupied = paths.metadataRoot() / ".minigit-index-clear-0" / "keep.txt";
    if (!check(files.writeTextFile(occupied, "keep").ok, "could not populate occupied scratch directory"))
    {
        return false;
    }

    return commitThrows(manager, "message", "the stage was cleaned, but index cleanup failed")
        && check(fileHas(paths.headFile(), "1")
                     && fileHas(paths.committedFile("1", "notes.txt"), "staged")
                     && !fs::exists(paths.stageFile("notes.txt"))
                     && fileHas(paths.indexFile(), "notes.txt\n")
                     && fileHas(occupied, "keep"),
                 "index failure must preserve the selection and report the completed commit and stage cleanup");
}

} // namespace

int main()
{
    TestDirectory directory;
    std::error_code error;
    if (!directory.create(std::filesystem::temp_directory_path(),
                          "minigit-manager-tests", error))
    {
        std::cerr << "Could not create test directory: " << error.message() << '\n';
        return 1;
    }

    bool passed = false;
    try
    {
        const auto root = directory.path();
        passed = checkConstruction(root);
        passed = checkFreshInit(root) && passed;
        passed = checkRepeatedInit(root) && passed;
        passed = checkCrlfMetadataIsValid(root) && passed;
        passed = checkMinigitFile(root) && passed;
        passed = checkDamagedRepositories(root) && passed;
        passed = checkAddedFiles(root) && passed;
        passed = checkAddFailures(root) && passed;
        passed = checkLog(root / "log") && passed;
        passed = checkAddScratchNamedFile(root, ".minigit-replace-0", "add-scratch-name") && passed;
        passed = checkAddScratchNamedFile(root, ".MINIGIT-REPLACE-0", "add-scratch-name-upper") && passed;
        passed = checkCommittedFiles(root / "commit-success") && passed;
        passed = checkCommitPreservesIndexHardLinks(root / "commit-index-hard-links") && passed;
        passed = checkCommitFailures(root / "commit-errors") && passed;
        passed = checkCommitUpdateFailures(root) && passed;
        passed = checkCommitIndexCleanupFailure(root / "commit-index-error") && passed;
    }
    catch (const std::exception& failure)
    {
        passed = false;
        std::cerr << "MiniGitManager checks failed: " << failure.what() << '\n'; //wording updated
    }

    if (!directory.cleanup(error))
    {
        std::cerr << "Could not clean test directory: " << error.message() << '\n';
        return 1;
    }
    if (passed)
    {
        std::cout << "MiniGitManager construction and init checks passed\n"; //wording updated
    }
    return passed ? 0 : 1;
}
