#include <stdio.h>
#include "contracts.h"

int main(void) {
    char line[256];
    while (fgets(line, sizeof(line), stdin)) {
        int command, k;
        float a, b, step;

        if (sscanf(line, "%d", &command) != 1)
            continue;
        if (command == 1 && sscanf(line, "%*d %f %f %f", &a, &b, &step) == 3) {
            printf("%.9g\n", SinIntegral(a, b, step));
        } else if (command == 2 && sscanf(line, "%*d %d", &k) == 1) {
            printf("%.9g\n", Pi(k));
        } else {
            puts("Команды: 1 A B e или 2 K");
        }
    }
    return 0;
}
