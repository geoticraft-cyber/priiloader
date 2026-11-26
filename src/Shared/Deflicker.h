#ifndef PRIILOADER_DEFLICKER_H
#define PRIILOADER_DEFLICKER_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

size_t PatchDeflickerInExecutable(void* executable, size_t size);
size_t PatchDeflickerInCode(void* code, size_t size);

#ifdef __cplusplus
}
#endif

#endif
