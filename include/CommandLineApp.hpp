#pragma once

namespace minigit
{

// Parse terminal arguments and translate command failures into exit codes.
class CommandLineApp
{
public:
    // Dispatch init, add <file>, commit -m "<message>", or log. Errors print
    // "Error: ..." to stderr and return 1.
    int run(int argc, char* argv[]) const;
};

} // namespace minigit
