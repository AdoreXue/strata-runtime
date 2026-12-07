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
constexpr size_t kMaxLoadSegments = 16;

void note(std::string* reason, const char* text) {
    if (reason != nullptr) {
        *reason = text;
    }
}

/* The address space of one loaded object, plus the load bias that turns a
 * virtual address inside it into something dereferenceable.
 *
 * Bionic has no dladdr(), so the object owning an address is found by testing
 * the address against every object's PT_LOAD ranges. The same code path serves
 * glibc and Android, which is why the host tests cover the audit that ships.
 *
 * The load bias matters: on Android the loader does *not* rewrite the DT_*
 * entries inside .dynamic, so "d_un.d_ptr" there is still the link-time virtual
 * address. Treating it as a pointer is what crashed the M2 device test -- the
 * value landed in the NULL page. glibc instead hands out already-relocated
 * values. Module::resolve() accepts both spellings, and every read goes through
 * Module::read_word(), which refuses any address outside the object: a hostile
 * or merely odd object makes the audit fail, it never makes the process die. */
struct Module {
    uintptr_t bias = 0;

    struct Range {
        uintptr_t begin = 0;
        uintptr_t end = 0;
    };
    Range ranges[kMaxLoadSegments];
    size_t range_count = 0;

    bool contains(uintptr_t address, size_t size) const {
        if (address == 0 || size == 0 || size - 1 > UINTPTR_MAX - address) {
            return false;
        }
        const uintptr_t last = address + size - 1;
        for (size_t i = 0; i < range_count; ++i) {
            if (address >= ranges[i].begin && last < ranges[i].end) {
                return true;
            }
        }
        return false;
    }

    /* End of the segment holding "address" ("address" itself if none does).
     * Bounds variable-length data: symbol table, string table, hash chains. */
    uintptr_t segment_end(uintptr_t address) const {
        for (size_t i = 0; i < range_count; ++i) {
            if (address >= ranges[i].begin && address < ranges[i].end) {
                return ranges[i].end;
            }
        }
        return address;
    }

    /* A DT_* value as an address of at least "size" readable bytes, or 0 when it
     * points outside this object. Accepts an already-relocated value (glibc) and
     * a bare virtual address that needs the bias (bionic). */
    uintptr_t resolve(uintptr_t value, size_t size) const {
        if (value <= UINTPTR_MAX - bias) {
            const uintptr_t biased = bias + value;
            if (contains(biased, size)) {
                return biased;
            }
        }
        return contains(value, size) ? value : 0;
    }

    bool read_word(uintptr_t address, uint32_t* out) const {
        if (!contains(address, sizeof(uint32_t))) {
            return false;
        }
        *out = *reinterpret_cast<const uint32_t*>(address);
        return true;
    }
};

/* The .dynamic entries the scan needs, kept as raw values: they may or may not
 * be relocated, and only Module::resolve() decides. */
struct DynRefs {
    uintptr_t symtab = 0;
    uintptr_t strtab = 0;
    uintptr_t strsz = 0;
    uintptr_t hash = 0;
    uintptr_t gnu_hash = 0;
};

bool read_dyn(const Module& module, const ELF_DYN* dyn, DynRefs* refs) {
    const uintptr_t begin = reinterpret_cast<uintptr_t>(dyn);
    const uintptr_t end = module.segment_end(begin);
    for (uintptr_t at = begin; at <= end && end - at >= sizeof(ELF_DYN); at += sizeof(ELF_DYN)) {
        const auto* d = reinterpret_cast<const ELF_DYN*>(at);
        if (d->d_tag == DT_NULL) {
            return true;
        }
        switch (d->d_tag) {
        case DT_SYMTAB:
            refs->symtab = static_cast<uintptr_t>(d->d_un.d_ptr);
            break;
        case DT_STRTAB:
            refs->strtab = static_cast<uintptr_t>(d->d_un.d_ptr);
            break;
        case DT_STRSZ:
            refs->strsz = static_cast<uintptr_t>(d->d_un.d_val);
            break;
        case DT_HASH:
            refs->hash = static_cast<uintptr_t>(d->d_un.d_ptr);
            break;
        case DT_GNU_HASH:
            refs->gnu_hash = static_cast<uintptr_t>(d->d_un.d_ptr);
            break;
        default:
            break;
        }
    }
    return true;
}

/* Number of entries in the dynamic symbol table.
 *
 * DT_HASH gives it outright (nchain). A GNU-hash-only object (what modern
 * Android linkers emit) needs a walk: the highest symbol index reachable from
 * any bucket chain determines the table size. Every chain step is bounds
 * checked, so a corrupt chain stops the walk instead of running off the image. */
bool dynsym_count(const Module& module, const DynRefs& refs, uint32_t* out_count) {
    if (refs.hash != 0) {
        const uintptr_t hash = module.resolve(refs.hash, 2 * sizeof(uint32_t));
        if (hash == 0) {
            return false;
        }
        uint32_t nchain = 0;
        if (!module.read_word(hash + sizeof(uint32_t), &nchain)) { /* hash[1] */
            return false;
        }
        if (nchain > kMaxSymbols) {
            return false;
        }
        *out_count = nchain;
        return true;
    }

    if (refs.gnu_hash == 0) {
        return false;
    }
    const uintptr_t gnu = module.resolve(refs.gnu_hash, 4 * sizeof(uint32_t));
    if (gnu == 0) {
        return false;
    }
    uint32_t header[3] = {0, 0, 0};
    for (uint32_t i = 0; i < 3; ++i) {
        if (!module.read_word(gnu + i * sizeof(uint32_t), &header[i])) {
            return false;
        }
    }
    const uint32_t nbuckets = header[0];
    const uint32_t symoffset = header[1];
    const uint32_t bloom_size = header[2];
    if (nbuckets == 0 || symoffset > kMaxSymbols || bloom_size > (1u << 24)) {
        return false;
    }
    /* header(4 words) + bloom(nbuckets of ElfW(Addr)) + buckets + chains */
    const uintptr_t word_size = sizeof(uintptr_t) / sizeof(uint32_t);
    const uintptr_t buckets =
        gnu + (4 + static_cast<uintptr_t>(bloom_size) * word_size) * sizeof(uint32_t);
    const uintptr_t chains = buckets + static_cast<uintptr_t>(nbuckets) * sizeof(uint32_t);

    uint32_t last = 0;
    bool any = false;
    for (uint32_t i = 0; i < nbuckets; ++i) {
        uint32_t sym = 0;
        if (!module.read_word(buckets + i * sizeof(uint32_t), &sym)) {
            return false;
        }
        if (sym == 0) {
            continue;
        }
        if (sym < symoffset) {
            return false;
        }
        uint32_t idx = sym - symoffset;
        while (true) {
            uint32_t chain = 0;
            if (!module.read_word(chains + idx * sizeof(uint32_t), &chain)) {
                return false;
            }
            if ((chain & 1u) != 0) {
                break;
            }
            if (++idx > kMaxSymbols) {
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

/* Push the name at "strtab + offset" when it is NUL-terminated inside both the
 * declared string table and the segment that holds it. */
void push_name(const Module& module, uintptr_t strtab, uintptr_t strtab_end, uint32_t offset,
               std::vector<std::string>* out) {
    if (offset == 0 || strtab > UINTPTR_MAX - offset) {
        return;
    }
    const uintptr_t at = strtab + offset;
    if (at >= strtab_end) {
        return;
    }
    const uintptr_t segment = module.segment_end(at);
    const uintptr_t limit = segment < strtab_end ? segment : strtab_end;
    if (at >= limit) {
        return;
    }
    const auto* name = reinterpret_cast<const char*>(at);
    if (name[0] == '\0' || std::memchr(name, '\0', static_cast<size_t>(limit - at)) == nullptr) {
        return;
    }
    out->push_back(std::string(name));
}

bool collect(const Module& module, const DynRefs& refs, std::vector<std::string>* out,
             std::string* reason) {
    if (refs.symtab == 0 || refs.strtab == 0) {
        note(reason, "no DT_SYMTAB/DT_STRTAB in .dynamic");
        return false;
    }
    uint32_t count = 0;
    if (!dynsym_count(module, refs, &count)) {
        note(reason, "cannot size the dynamic symbol table");
        return false;
    }
    if (count == 0 || count > kMaxSymbols) {
        note(reason, "dynamic symbol table is empty or implausibly large");
        return false;
    }
    const uintptr_t symtab = module.resolve(refs.symtab, static_cast<size_t>(count) * sizeof(ELF_SYM));
    if (symtab == 0) {
        note(reason, "DT_SYMTAB is outside the object");
        return false;
    }
    const uintptr_t strtab = module.resolve(refs.strtab, 1);
    if (strtab == 0) {
        note(reason, "DT_STRTAB is outside the object");
        return false;
    }
    uintptr_t strtab_end = 0;
    if (refs.strsz != 0) {
        const uintptr_t declared = module.resolve(refs.strtab, refs.strsz);
        if (declared != 0) {
            strtab_end = declared + refs.strsz;
        }
    }
    if (strtab_end == 0) {
        strtab_end = module.segment_end(strtab);
    }

    out->clear();
    out->reserve(count / 8 + 8);
    for (uint32_t i = 0; i < count; ++i) {
        const ELF_SYM& sym = reinterpret_cast<const ELF_SYM*>(symtab)[i];
        if (sym.st_shndx != SHN_UNDEF) {
            continue;
        }
        push_name(module, strtab, strtab_end, sym.st_name, out);
    }
    return true;
}

struct LocateCtx {
    uintptr_t address = 0;
    const ELF_DYN* dyn = nullptr;
    Module module;
};

int locate_cb(struct dl_phdr_info* info, size_t, void* data) {
    auto* ctx = static_cast<LocateCtx*>(data);
    Module module;
    module.bias = static_cast<uintptr_t>(info->dlpi_addr);
    const ELF_DYN* dyn = nullptr;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const auto& ph = info->dlpi_phdr[i];
        const uintptr_t vaddr = static_cast<uintptr_t>(ph.p_vaddr);
        if (ph.p_type == PT_LOAD) {
            if (ph.p_memsz == 0 || vaddr > UINTPTR_MAX - module.bias) {
                continue;
            }
            const uintptr_t begin = module.bias + vaddr;
            if (ph.p_memsz > UINTPTR_MAX - begin) {
                continue;
            }
            if (module.range_count < kMaxLoadSegments) {
                module.ranges[module.range_count].begin = begin;
                module.ranges[module.range_count].end = begin + ph.p_memsz;
                ++module.range_count;
            }
        } else if (ph.p_type == PT_DYNAMIC && vaddr <= UINTPTR_MAX - module.bias) {
            dyn = reinterpret_cast<const ELF_DYN*>(module.bias + vaddr);
        }
    }
    if (!module.contains(ctx->address, 1)) {
        return 0; /* not this object; keep looking */
    }
    ctx->module = module;
    ctx->dyn = dyn;
    return 1;
}

}  // namespace

bool imported_symbols(void* any_symbol_in_this_object, std::vector<std::string>* out,
                      std::string* reason) {
    if (out == nullptr) {
        note(reason, "no output vector");
        return false;
    }
    out->clear();
    if (any_symbol_in_this_object == nullptr) {
        note(reason, "null symbol address");
        return false;
    }
    LocateCtx ctx;
    ctx.address = reinterpret_cast<uintptr_t>(any_symbol_in_this_object);
    dl_iterate_phdr(locate_cb, &ctx);
    if (ctx.dyn == nullptr) {
        note(reason, ctx.module.range_count != 0 ? "object has no PT_DYNAMIC"
                                                 : "symbol address belongs to no loaded object");
        return false;
    }
    DynRefs refs;
    if (!read_dyn(ctx.module, ctx.dyn, &refs)) {
        note(reason, "cannot read .dynamic");
        return false;
    }
    return collect(ctx.module, refs, out, reason);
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
