#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace stratum {

/* Imported (undefined) dynamic symbols of one loaded object.
 *
 * This is the mechanical part of the ADR-0013 symbol audit: we read the
 * .dynsym of the object that backs "any_symbol_in_this_object" and return the
 * names whose st_shndx is SHN_UNDEF. Only .dynsym is read; .symtab is normally
 * stripped away in shipped libraries.
 *
 * The scan tolerates both loader behaviours: .dynamic entries that are already
 * relocated (glibc) and entries that still hold link-time virtual addresses
 * (bionic). Every read is bounds checked against the object's PT_LOAD ranges, so
 * a malformed object makes the scan fail with "false" -- it never crashes the
 * process. "reason" receives a short explanation when that happens.
 *
 * Returns false when the object cannot be located (not loaded), when its
 * .dynamic cannot be read, or when it has no usable symbol table. */
bool imported_symbols(void* any_symbol_in_this_object, std::vector<std::string>* out,
                      std::string* reason = nullptr);

/* Test hook: same scan, but for a file on disk (used by the host test to assert
 * the scanner itself is correct without dlopen). */
bool imported_symbols_from_file(const char* path, std::vector<std::string>* out);

}  // namespace stratum
