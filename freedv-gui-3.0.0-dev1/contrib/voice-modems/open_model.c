#include "open_model.h"
#ifdef _WIN32
#include <windows.h>
#include <stdlib.h>
#endif

FILE *open_voice_model(const char *path)
{
#ifdef _WIN32
    int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (size == 0) return NULL;
    wchar_t *wide = (wchar_t *)malloc((size_t)size * sizeof(*wide));
    if (!wide) return NULL;
    FILE *model = NULL;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, size))
        model = _wfopen(wide, L"rb");
    free(wide);
    return model;
#else
    return fopen(path, "rb");
#endif
}
