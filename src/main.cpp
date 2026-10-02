#include "app/app.hpp"
#include "app/app_options.hpp"

int main(int argc, char* argv[])
{
    const std::optional<app_options> options = parse_app_options(argc, argv);
    if (!options)
        return 64;  // EX_USAGE: bad command line, usage already printed.

    // Everything is torn down by app's destructor when this scope ends.
    std::optional<app> game = app::create(*options);
    if (!game)
        return 1;
    return game->run();
}
