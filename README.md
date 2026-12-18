# MiniGit · CSC350

MiniGit is a C++17 command-line tool for saving local file snapshots.
Run it from the folder you want to track. Each repository keeps its own
history in `.minigit/`, separate from Git's `.git/` directory.

## Build and test

Install CMake 3.20 or newer and a C++17 compiler. Start in the folder
containing `CMakeLists.txt`. Use Terminal on macOS or Linux and PowerShell
on Windows. Keep the same shell open for the example below.

### macOS and Linux

Use the Xcode Command Line Tools on macOS or GCC or Clang with Make on
Linux. Save the executable's absolute path so you can run it from another folder.

```sh
cmake -S . -B build -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
mini="$PWD/build/minigit"
```

### Windows with MinGW

Use MinGW-w64 with GCC and `mingw32-make`. For an MSYS2 installation,
put the matching compiler and runtime first on the current session's
PATH. Adjust the first line if you installed MSYS2 elsewhere.

```powershell
$env:Path = "C:\msys64\mingw64\bin;$env:Path"
cmake -S . -B cmake-build-readme -G "MinGW Makefiles"
cmake --build cmake-build-readme --parallel 4
ctest --test-dir cmake-build-readme --output-on-failure
$mini = (Resolve-Path .\cmake-build-readme\minigit.exe).Path
```

### Windows with Visual Studio 2022

Install **Desktop development with C++** and the CMake tools.

```powershell
cmake -S . -B cmake-build-vs -G "Visual Studio 17 2022"
cmake --build cmake-build-vs --config Release
ctest --test-dir cmake-build-vs -C Release --output-on-failure
$mini = (Resolve-Path .\cmake-build-vs\Release\minigit.exe).Path
```

## Commands

| Command | Behavior |
| --- | --- |
| `minigit init` | Creates a repository in the current folder. Running it again preserves a valid repository. |
| `minigit add <file>` | Stages a copy of one file using its relative path. Run it again after editing to update the staged copy. |
| `minigit commit -m "<message>"` | Saves a snapshot using the staged changes and clears the selection. Requires a staged file and a nonblank message. |
| `minigit log` | Shows commits newest first, including each ID, parent, time and message. An empty history prints `No commits yet`. |

## Try it in a temporary folder

### macOS and Linux

Run this in the shell where you set `mini`. The parentheses keep the
directory change local to the example.

```sh
(
    set -e
    demo=$(mktemp -d)
    echo "Demo folder: $demo"
    cd "$demo"
    "$mini" init
    echo "First version" > notes.txt
    "$mini" add notes.txt
    "$mini" commit -m "Save notes"
    echo "Second line" >> notes.txt
    "$mini" add notes.txt
    "$mini" commit -m "Expand notes"
    "$mini" log
)
```

### Windows

PowerShell uses `& $mini` to run the executable by its full path.
This example creates a fresh folder so the demo files stay outside the source tree.

```powershell
$demo = New-Item -ItemType Directory -Path (Join-Path $env:TEMP ([guid]::NewGuid().ToString()))
Push-Location $demo.FullName
try {
    & $mini init
    Set-Content notes.txt "First version"
    & $mini add notes.txt
    & $mini commit -m "Save notes"
    Add-Content notes.txt "Second line"
    & $mini add notes.txt
    & $mini commit -m "Expand notes"
    & $mini log
} finally {
    Pop-Location
}
```

The example returns to the source folder. Use `$demo.FullName` to find the saved files.

### Expected results

On all platforms, the log should show commit 2 (`Expand notes`) before commit 1 (`Save notes`).

Successful commands exit with code 0. Invalid input, such as adding a missing
file, prints a message starting with `Error:` to standard error and exits
with code 1. Check `$LASTEXITCODE` immediately after a command in PowerShell.

## Storage and project resources

Inside `.minigit/`, `stage/` holds file copies and `index.txt` lists selected
paths. The `commits/` folder stores snapshots. `HEAD` identifies the latest
commit and `next-id.txt` holds the next available ID.

- [Storage format](docs/storage-format.md)
- [Classroom Git and GitHub workflow](docs/tutorial.md)
- [Starter issue drafts](issue-drafts/)
