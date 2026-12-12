// Boot the recompiled game from an adb shell (offscreen; D3D_DUMP=N writes PNG frames).
// usage: boot PsoBB.exe <game dir>
// env: IMPORT_TRACE=1 logs every import call, FILE_TRACE=1 logs CreateFileA, SEH_TRACE=1 raises.
#include <stdio.h>
int game_main(const char *exe, const char *root);

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s PsoBB.exe gamedir\n", argv[0]); return 2; }
    setvbuf(stdout, NULL, _IONBF, 0);
    return game_main(argv[1], argv[2]);
}
