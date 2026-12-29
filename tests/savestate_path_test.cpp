#include "../arm9/source/SaveStatePath.hxx"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

static void checkPath(const char* rom, const char* expected)
{
    char path[256];
    assert(prepareSaveStatePath(rom, path, sizeof(path), false));
    assert(strcmp(path, expected) == 0);
    assert(prepareSaveStatePath(rom, path, strlen(expected) + 1, false));
    assert(!prepareSaveStatePath(rom, path, strlen(expected), false));
    assert(errno == ENAMETOOLONG);
}

int main()
{
    checkPath("game.a26", "sav/game.sav");
    checkPath("game.bin", "sav/game.sav");
    checkPath("/roms/a2600/game.a26", "/roms/a2600/sav/game.sav");
    checkPath("sd:/roms/a2600/Game Demo.a26", "sd:/roms/a2600/sav/Game Demo.sav");
    checkPath("fat:/game.a26", "fat:/sav/game.sav");
    checkPath("roms/2600/game.a26", "roms/2600/sav/game.sav");
    checkPath("/roms.v1/game.rev2.a26", "/roms.v1/sav/game.rev2.sav");
    checkPath("game", "sav/game.sav");
    checkPath("/game.a26", "/sav/game.sav");
    const std::string longestRom(199, 'a');
    const std::string longestState = "sav/" + longestRom + ".sav";
    checkPath(longestRom.c_str(), longestState.c_str());

    char path[512];
    assert(!prepareSaveStatePath("", path, sizeof(path), false));
    assert(errno == EINVAL);
    assert(!prepareSaveStatePath("/roms/", path, sizeof(path), false));
    assert(errno == EINVAL);

    char temporary[] = "/tmp/stellads-save-path-XXXXXX";
    const char* root = mkdtemp(temporary);
    assert(root);
    const std::string rom = std::string(root) + "/Game.a26";
    const std::string directory = std::string(root) + "/sav";
    const std::string state = directory + "/Game.sav";
    assert(prepareSaveStatePath(rom.c_str(), path, sizeof(path), false));
    struct stat info;
    assert(stat(directory.c_str(), &info) != 0 && errno == ENOENT);
    assert(prepareSaveStatePath(rom.c_str(), path, sizeof(path), true));
    assert(strcmp(path, state.c_str()) == 0);
    assert(stat(directory.c_str(), &info) == 0 && S_ISDIR(info.st_mode));
    assert(prepareSaveStatePath(rom.c_str(), path, sizeof(path), true));

    FILE* fp = fopen(path, "wb");
    assert(fp && fwrite("state", 5, 1, fp) == 1 && fclose(fp) == 0);
    assert(prepareSaveStatePath(rom.c_str(), path, sizeof(path), false));
    fp = fopen(path, "rb");
    char contents[6] = {};
    assert(fp && fread(contents, 5, 1, fp) == 1 && fclose(fp) == 0);
    assert(strcmp(contents, "state") == 0);

    char workingDirectory[4096];
    assert(getcwd(workingDirectory, sizeof(workingDirectory)));
    assert(chdir(root) == 0);
    assert(prepareSaveStatePath("Game.a26", path, sizeof(path), false));
    assert(strcmp(path, "sav/Game.sav") == 0);
    fp = fopen(path, "rb");
    assert(fp && fread(contents, 5, 1, fp) == 1 && fclose(fp) == 0);
    assert(strcmp(contents, "state") == 0);
    assert(chdir(workingDirectory) == 0);

    const std::string missing = std::string(root) + "/missing/game.a26";
    assert(!prepareSaveStatePath(missing.c_str(), path, sizeof(path), true));
    assert(errno == ENOENT);
    assert(unlink(state.c_str()) == 0);
    assert(rmdir(directory.c_str()) == 0);
    fp = fopen(directory.c_str(), "wb");
    assert(fp && fclose(fp) == 0);
    assert(!prepareSaveStatePath(rom.c_str(), path, sizeof(path), true));
    assert(errno == ENOTDIR);
    assert(unlink(directory.c_str()) == 0);
    assert(rmdir(root) == 0);
    puts("Save-state paths: browser/argv, device prefixes, bounds and filesystem errors OK");
}
