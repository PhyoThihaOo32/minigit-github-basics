#pragma once

namespace minigit
{

// Parse terminal arguments and translate command failures into exit codes.
class CommandLineApp
{
public:
    // Accept "minigit init" and "minigit add <file>". Errors print
    // "Error: ..." to stderr and return 1.
    int run(int argc, char* argv[]) const;
};

} // namespace minigit
