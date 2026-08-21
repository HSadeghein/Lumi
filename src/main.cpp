#include "app/app.hpp"

int main(int argc, char* argv[])
{
    (void)argc;
    (void)argv;

    app_state app;
    if (!app_init(app))
    {
        app_shutdown(app);
        return 1;
    }

    app_run(app);
    app_shutdown(app);
    return 0;
}
