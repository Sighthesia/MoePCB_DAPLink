#include <stddef.h>

/* The upstream MRS example assumes newlib; this target is freestanding. */
size_t strlen(const char *text)
{
    size_t length = 0U;

    while (text[length] != '\0')
    {
        length++;
    }
    return length;
}

int printf(const char *format, ...)
{
    (void)format;
    return 0;
}
