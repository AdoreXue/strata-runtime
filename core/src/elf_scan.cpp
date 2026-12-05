#include "elf_scan.h"

#include <cstdio>
#include <cstring>

#include <elf.h>
#include <link.h>

#if defined(__LP64__)
#define ELF_EHDR Elf64_Ehdr
#define ELF_SHDR Elf64_Shdr
#define ELF_PHDR Elf64_Phdr
#define ELF_DYN Elf64_Dyn
#define ELF_SYM Elf64_Sym
#else
#define ELF_EHDR Elf32_Ehdr
#define ELF_SHDR Elf32_Shdr
#define ELF_PHDR Elf32_Phdr
#define ELF_DYN Elf32_Dyn
#define ELF_SYM Elf32_Sym
#endif

namespace stratum {
namespace {

constexpr uint32_t kMaxSymbols = 1u << 20; /* sanity bound: 1M symbols */

/* Number of entries in the dynamic symbol table.
 *
 * DT_HASH gives it outright (nchain). A GNU-hash-only object (which is what
 * modern Android linkers emit) needs a walk: the highest symbol index reachable
 * from any bucket chain determines the table size. */
bool dynsym_count(const ELF_DYN* dyn, uint32_t* out_count) {
    const uint32_t* hash = nullptr;      /* DT_HASH */
    const uint32_t* gnu_hash = nullptr;  /* DT_GNU_HASH */

    for (const ELF_DYN* d = dyn; d->d_tag != DT_NULL; ++d) {
        if (d->d_tag == DT_HASH) {
            hash = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(d->d_un.d_ptr));
        } else if (d->d_tag == DT_GNU_HASH) {
            gnu_hash = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(d->d_un.d_ptr));
        }
    }

    if (hash != nullptr) {
        *out_count = hash[1]; /* nchain == number of symtab entries */
        return *out_count <= kMaxSymbols;
    }

    if (gnu_hash != nullptr) {
        const uint32_t nbuckets = gnu_hash[0];
        const uint32_t symoffset = gnu_hash[1];
        const uint32_t bloom_size = gnu_hash[2];
        if (nbuckets == 0 || symoffset > kMaxSymbols) {
            return false;
        }
        /* header(4 words) + bloom(nbuckets of ElfW(Addr)) + buckets + chains */
        const size_t word_size = sizeof(uintptr_t) / sizeof(uint32_t);
        const uint32_t* buckets = gnu_hash + 4 + bloom_size * static_cast<uint32_t>(word_size);
        const uint32_t* chains = buckets + nbuckets;

        uint32_t last = 0;
        bool any = false;
        for (uint32_t i = 0; i < nbuckets; ++i) {
            uint32_t sym = buckets[i];
            if (sym == 0) {
                continue;
            }
            if (sym < symoffset) {
                return false;
            }
            uint32_t idx = sym - symoffset;
            while (true) {
                if ((chains[idx] & 1u) != 0) {
                    break;
                }
                ++idx;
                if (idx > kMaxSymbols) {
                    return false;
                }
            }
            const uint32_t candidate = symoffset + idx;
            if (!any || candidate > last) {
                last = candidate;
                any = true;
            }
        }
        *out_count = any ? last + 1 : symoffset;
        return *out_count <= kMaxSymbols;
    }

    return false;
}

bool collect(const ELF_DYN* dyn, bool relocated, std::vector<std::string>* out) {
    const ELF_SYM* symtab = nullptr;
    const char* strtab = nullptr;

    for (const ELF_DYN* d = dyn; d->d_tag != DT_NULL; ++d) {
        if (d->d_tag == DT_SYMTAB) {
            symtab = reinterpret_cast<const ELF_SYM*>(static_cast<uintptr_t>(d->d_un.d_ptr));
        } else if (d->d_tag == DT_STRTAB) {
            strtab = reinterpret_cast<const char*>(static_cast<uintptr_t>(d->d_un.d_ptr));
        }
    }
    (void)relocated;
    if (symtab == nullptr || strtab == nullptr) {
        return false;
    }

    uint32_t count = 0;
    if (!dynsym_count(dyn, &count)) {
        return false;
    }

    out->clear();
    out->reserve(count / 8 + 8);
    for (uint32_t i = 0; i < count; ++i) {
        const ELF_SYM& sym = symtab[i];
        if (sym.st_shndx != SHN_UNDEF) {
            continue;
        }
        if (sym.st_name == 0) {
            continue;
        }
        const char* name = strtab + sym.st_name;
        if (name[0] == '\0') {
            continue;
        }
        out->push_back(std::string(name));
    }
    return true;
}

struct LocateCtx {
    uintptr_t address = 0;
    const ELF_DYN* dyn = nullptr;
};

/* Bionic has no dladdr(), so the module owning `address` is found by testing
 * the address against each module's PT_LOAD ranges instead. The same code path
 * then works on glibc (host tests) and on Android, which is why the tests can
 * cover the audit that actually ships. */
int locate_cb(struct dl_phdr_info* info, size_t, void* data) {
    auto* ctx = static_cast<LocateCtx*>(data);
    bool contains = false;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        if (info->dlpi_phdr[i].p_type != PT_LOAD) {
            continue;
        }
        const uintptr_t start = info->dlpi_addr + info->dlpi_phdr[i].p_vaddr;
        const uintptr_t end = start + info->dlpi_phdr[i].p_memsz;
        if (ctx->address >= start && ctx->address < end) {
            contains = true;
            break;
        }
    }
    if (!contains) {
        return 0;
    }
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) {
            ctx->dyn = reinterpret_cast<const ELF_DYN*>(
                info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
            return 1;
        }
    }
    return 1;
}

}  // namespace

bool imported_symbols(void* any_symbol_in_this_object, std::vector<std::string>* out) {
    if (any_symbol_in_this_object == nullptr || out == nullptr) {
        return false;
    }
    LocateCtx ctx;
    ctx.address = reinterpret_cast<uintptr_t>(any_symbol_in_this_object);
    dl_iterate_phdr(locate_cb, &ctx);
    if (ctx.dyn == nullptr) {
        return false;
    }
    return collect(ctx.dyn, true, out);
}

bool imported_symbols_from_file(const char* path, std::vector<std::string>* out) {
    if (path == nullptr || out == nullptr) {
        return false;
    }
    FILE* f = std::fopen(path, "rb");
    if (f == nullptr) {
        return false;
    }
    std::fseek(f, 0, SEEK_END);
    const long length = std::ftell(f);
    if (length <= 0 || length > (64L << 20)) {
        std::fclose(f);
        return false;
    }
    std::fseek(f, 0, SEEK_SET);
    std::vector<unsigned char> image(static_cast<size_t>(length));
    const size_t read = std::fread(image.data(), 1, image.size(), f);
    std::fclose(f);
    if (read != image.size()) {
        return false;
    }

    if (image.size() < sizeof(ELF_EHDR)) {
        return false;
    }
    const auto* ehdr = reinterpret_cast<const ELF_EHDR*>(image.data());
    if (std::memcmp(ehdr->e_ident, ELFMAG, SELFMAG) != 0) {
        return false;
    }
    if (ehdr->e_shentsize != sizeof(ELF_SHDR) || ehdr->e_shoff == 0) {
        return false;
    }
    if (ehdr->e_shoff + static_cast<size_t>(ehdr->e_shnum) * sizeof(ELF_SHDR) > image.size()) {
        return false;
    }
    const auto* shdrs = reinterpret_cast<const ELF_SHDR*>(image.data() + ehdr->e_shoff);

    const ELF_SHDR* dynsym = nullptr;
    for (int i = 0; i < ehdr->e_shnum; ++i) {
        if (shdrs[i].sh_type == SHT_DYNSYM) {
            dynsym = &shdrs[i];
            break;
        }
    }
    if (dynsym == nullptr || dynsym->sh_entsize != sizeof(ELF_SYM) ||
        dynsym->sh_link >= static_cast<uint32_t>(ehdr->e_shnum)) {
        return false;
    }
    const ELF_SHDR& dynstr = shdrs[dynsym->sh_link];
    if (dynsym->sh_offset + dynsym->sh_size > image.size() ||
        dynstr.sh_offset + dynstr.sh_size > image.size()) {
        return false;
    }

    const auto* syms = reinterpret_cast<const ELF_SYM*>(image.data() + dynsym->sh_offset);
    const char* strings = reinterpret_cast<const char*>(image.data() + dynstr.sh_offset);
    const size_t sym_count = dynsym->sh_size / sizeof(ELF_SYM);

    out->clear();
    for (size_t i = 0; i < sym_count; ++i) {
        const ELF_SYM& sym = syms[i];
        if (sym.st_shndx != SHN_UNDEF || sym.st_name >= dynstr.sh_size) {
            continue;
        }
        const char* name = strings + sym.st_name;
        if (name[0] == '\0') {
            continue;
        }
        out->push_back(std::string(name));
    }
    return true;
}

}  // namespace stratum
