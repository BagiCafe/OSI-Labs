#include <dlfcn.h>
#include <stdio.h>

int main(void) {
    const char *paths[] = { "./libimpl1.so", "./libimpl2.so" };
    int active = 0, switch_library;
    char line[256];

    do {
        void *handle = dlopen(paths[active], RTLD_NOW);
        if (!handle) {
            fprintf(stderr, "%s\n", dlerror());
            return 1;
        }

        float (*integral)(float, float, float) = (float (*)(float, float, float))dlsym(handle, "SinIntegral");
        float (*pi)(int) = (float (*)(int))dlsym(handle, "Pi");
        if (!integral || !pi) {
            fprintf(stderr, "В %s нет SinIntegral или Pi\n", paths[active]);
            dlclose(handle);
            return 1;
        }
        printf("Реализация %d\n", active + 1);

        switch_library = 0;
        while (fgets(line, sizeof(line), stdin)) {
            int command, k;
            float a, b, step;

            if (sscanf(line, "%d", &command) != 1)
                continue;
            if (command == 1 && sscanf(line, "%*d %f %f %f", &a, &b, &step) == 3) {
                printf("%.9g\n", integral(a, b, step));
            } else if (command == 2 && sscanf(line, "%*d %d", &k) == 1) {
                printf("%.9g\n", pi(k));
            } else if (command == 0) {
                switch_library = 1;
                break;
            } else {
                puts("Команды: 0, 1 A B e или 2 K");
            }
        }
        dlclose(handle);
        active = 1 - active;
    } while (switch_library);
    return 0;
}