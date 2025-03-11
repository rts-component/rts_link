#include "rts_elf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

elf_file_t *rts_elf_load(const char *filename)
{
    size_t fsize;
    int pos;
    char *buf;
    FILE *fp;
    elf_file_t *ef;
    Elf32_Shdr *sh;
    uint16_t i;
    int ret;

    fp = fopen(filename, "rb");
    if (!fp)
    {
        return NULL;
    }

    ef = (elf_file_t *)malloc(sizeof(*ef));
    if (!ef)
    {
        return NULL;
    }

    pos = fseek(fp, 0, SEEK_END);
    fsize = (size_t)ftell(fp);
    fseek(fp, pos, SEEK_SET);

    buf = (char *)malloc(fsize);
    if (!buf)
    {
        return NULL;
    }

    ret = fread(buf, fsize, 1, fp);
    fclose(fp);
    if (ret != 1)
    {
        return NULL;
    }

    ef->data = buf;

    ef->ehdr = (Elf32_Ehdr *)buf;

    Elf32_Ehdr *h = (Elf32_Ehdr *)buf;

    if (!(h->e_ident[EI_MAG0] == 0x7f &&
          h->e_ident[EI_MAG1] == 'E' &&
          h->e_ident[EI_MAG2] == 'L' && h->e_ident[EI_MAG3] == 'F'))
    {
        free(ef);
        free(buf);
        return NULL;
    }

    ef->phdr = (Elf32_Phdr *)(buf + ef->ehdr->e_phoff);
    ef->shdr = (Elf32_Shdr *)(buf + ef->ehdr->e_shoff);
    ef->shstring = buf + ef->shdr[ef->ehdr->e_shstrndx].sh_offset;

    for (i = 0, sh = ef->shdr; i < ef->ehdr->e_shnum; i++, sh++)
    {
        if (sh->sh_type == SHT_SYMTAB)
        {
            ef->symtab = (Elf32_Sym *)(buf + sh->sh_offset);
            ef->nsyms = sh->sh_size / sh->sh_entsize;
            continue;
        }

        if (sh->sh_type == SHT_STRTAB)
        {
            if (!strcmp(".strtab", ef->shstring + sh->sh_name))
            {
                ef->string = buf + sh->sh_offset;
            }
        }
    }

    return ef;
}

void rts_elf_unload(elf_file_t **p)
{
    if (*p)
    {
        if ((*p)->data)
            free((*p)->data);

        free(*p);
        *p = NULL;
    }
}