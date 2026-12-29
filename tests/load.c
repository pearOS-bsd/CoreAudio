// load.c: dlopen each framework that imports CoreAudio, every symbol bound at once (RTLD_NOW).  Run with and without
// DYLD_FRAMEWORK_PATH pointing at ours: ours must load everything Apple's loads.
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <mach-o/dyld.h>

int main(int argc, char **argv) {
    int bad = 0, ours = 0;
    for (int i = 1; i < argc; i++) {
        char path[1024];
        snprintf(path, sizeof path, "/System/Library/%s.framework/%s", argv[i], strrchr(argv[i], '/') + 1);
        if (!dlopen(path, RTLD_NOW)) {
            printf("FAIL %s: %s\n", argv[i], dlerror());
            bad++;
        }
    }
    for (uint32_t i = 0; i < _dyld_image_count(); i++)
        if (strstr(_dyld_get_image_name(i), "CoreAudio.framework/")) {
            printf("CoreAudio from %s\n", _dyld_get_image_name(i));
            ours++;
        }
    printf("%d frameworks, %d failed\n", argc - 1, bad);
    return bad != 0;
}
