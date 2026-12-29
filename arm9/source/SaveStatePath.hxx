#ifndef SAVE_STATE_PATH_HXX
#define SAVE_STATE_PATH_HXX

#include <errno.h>
#include <string.h>
#include <sys/stat.h>

inline bool prepareSaveStatePath(const char* rom, char* path, size_t capacity,
                                bool createDirectory)
{
    const char* slash = strrchr(rom, '/');
    const char* name = slash ? slash + 1 : rom;
    const char* dot = strrchr(name, '.');
    const size_t directoryLength = name - rom;
    const size_t nameLength = dot && dot != name ? dot - name : strlen(name);
    if (!*name)
    {
        errno = EINVAL;
        return false;
    }
    if (directoryLength + 4 + nameLength + 5 > capacity)
    {
        errno = ENAMETOOLONG;
        return false;
    }

    memcpy(path, rom, directoryLength);
    memcpy(path + directoryLength, "sav/", 4);
    memcpy(path + directoryLength + 4, name, nameLength);
    memcpy(path + directoryLength + 4 + nameLength, ".sav", 5);
    if (!createDirectory) return true;

    // Temporarily terminate at the save directory, retaining device prefixes.
    path[directoryLength + 3] = '\0';
    bool ready = mkdir(path, 0777) == 0;
    if (!ready && errno == EEXIST)
    {
        struct stat info;
        ready = stat(path, &info) == 0;
        if (ready && !S_ISDIR(info.st_mode))
        {
            errno = ENOTDIR;
            ready = false;
        }
    }
    path[directoryLength + 3] = '/';
    return ready;
}

#endif
