// SPDX-License-Identifier: GPL-3.0-or-later
// Zig's libc++abi calls aligned_alloc even on pre-2.16 glibc.
#include <stdlib.h>
#include <errno.h>
__attribute__((visibility("hidden")))
void *aligned_alloc(size_t alignment,size_t size) {
    void *result=NULL;
    if(alignment && alignment<sizeof(void*) && !(alignment&(alignment-1)))
        alignment=sizeof(void*);
    int error=posix_memalign(&result,alignment,size);
    if(error){errno=error;return NULL;}
    return result;
}
