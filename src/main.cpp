#include "app/App.hpp"

int main(int argc, char* argv[])
{
    (void)argc;
    (void)argv;

    AppState app;
    if (!AppInit(app))
    {
        AppShutdown(app);
        return 1;
    }

    AppRun(app);
    AppShutdown(app);
    return 0;
}
