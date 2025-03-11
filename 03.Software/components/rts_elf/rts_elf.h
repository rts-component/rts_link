#ifndef _RTS_ELF_H_
#define _RTS_ELF_H_
#ifdef __cplusplus
extern "C"
{
#endif
#include "elf32.h"

#define EI_MAG0 0 /* File identification */
#define EI_MAG1 1
#define EI_MAG2 2
#define EI_MAG3 3

#define SHT_SYMTAB 2
#define SHT_STRTAB 3

#define PT_LOAD 1

#define alignup(x, a) (((x) + ((a) - 1)) & ~((a) - 1))
#define swap(a, b)  \
    {               \
        (a) ^= (b); \
        (b) ^= (a); \
        (a) ^= (b); \
    }

    typedef struct
    {
        Elf32_Ehdr *ehdr;
        Elf32_Phdr *phdr;
        Elf32_Shdr *shdr;
        Elf32_Sym *symtab;
        int nsyms;
        char *shstring;
        char *string;
        char *data;
    } elf_file_t;

    elf_file_t *rts_elf_load(const char *filename);
    void rts_elf_unload(elf_file_t **p);

#ifdef __cplusplus
}
#endif
#endif