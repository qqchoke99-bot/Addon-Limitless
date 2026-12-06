// Offline integration check for ClientVtableProbe. This approximates relative
// relocations in one private file mapping; it is NOT an Android dynamic linker or an
// on-device ABI test. The copyrighted game library is supplied separately.
// Compile using the command in docs/ENGINE-LAYOUT-26.62.md.
// /tmp/check_client_probe /path/to/libminecraftpe.so
#include "android/ClientVtableProbe.h"
#include <elf.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

using namespace tacz::android;
int main(int argc, char** argv) {
    if (argc != 2) { std::fprintf(stderr, "expected path to AArch64 engine image\n"); return 2; }
    int const fd = open(argv[1], O_RDONLY);
    struct stat st{};
    if (fd < 0 || fstat(fd, &st) || st.st_size < 0) {
        std::perror("open/stat"); return 2;
    }
    auto const size = static_cast<std::size_t>(st.st_size);
    constexpr std::size_t rela = 0xaf49d0, relaSize = 0x18188e8;
    constexpr std::size_t text = 0x6834c80, textSize = 0xcd9ed48;
    if (size < text + textSize || size < rela + relaSize || size < sizeof(Elf64_Ehdr)) {
        std::fprintf(stderr, "image is too small for the 1.26.62 layout\n"); close(fd); return 2;
    }
    auto* p = static_cast<unsigned char*>(mmap(nullptr, size, PROT_READ | PROT_WRITE,
                                               MAP_PRIVATE, fd, 0));
    close(fd);
    if (p == MAP_FAILED) { std::perror("mmap"); return 2; }
    Elf64_Ehdr header{};
    std::memcpy(&header, p, sizeof(header));
    if (std::memcmp(header.e_ident, ELFMAG, SELFMAG) != 0 ||
        header.e_ident[EI_CLASS] != ELFCLASS64 || header.e_ident[EI_DATA] != ELFDATA2LSB ||
        header.e_machine != EM_AARCH64) {
        std::fprintf(stderr, "not a little-endian AArch64 ELF64 image\n");
        munmap(p, size); return 2;
    }
    auto const base = reinterpret_cast<std::uintptr_t>(p);
    for (std::size_t i = 0; i + sizeof(Elf64_Rela) <= relaSize; i += sizeof(Elf64_Rela)) {
        Elf64_Rela r{};
        std::memcpy(&r, p + rela + i, sizeof(r));
        if (ELF64_R_TYPE(r.r_info) != R_AARCH64_RELATIVE || ELF64_R_SYM(r.r_info) != 0 ||
            r.r_offset > size - sizeof(std::uintptr_t)) continue;
        auto const value = base + static_cast<std::uintptr_t>(r.r_addend);
        std::memcpy(p + r.r_offset, &value, sizeof(value));
    }
    MemoryView::Range ranges[] = {
        {base, base + text, false}, {base + text, base + text + textSize, true},
        {base + text + textSize, base + size, false}
    };
    auto const found = probeClientVtables({ranges, 3}, base + 0x9b7b338);
    std::printf("found %zu candidates\n", found.size());
    for (auto const& v : found)
        std::printf("point=%#lx typeinfo=%#lx slot30=%#lx slot31=%#lx\n",
                    static_cast<unsigned long>(v.addressPoint - base),
                    static_cast<unsigned long>(v.typeinfo - base),
                    static_cast<unsigned long>(v.slot30 - base),
                    static_cast<unsigned long>(v.slot31 - base));
    auto const players = probePlayerVtables({ranges, 3}, base + 0x1020287c);
    std::printf("found %zu LocalPlayer candidates\n", players.size());
    for (auto const& v : players)
        std::printf("point=%#lx typeinfo=%#lx slot78=%#lx\n",
                    static_cast<unsigned long>(v.addressPoint - base),
                    static_cast<unsigned long>(v.typeinfo - base),
                    static_cast<unsigned long>(v.carriedItem - base));
    bool const ok = players.size() == 1 && players[0].addressPoint == base + 0x139f74e0 &&
                    players[0].typeinfo == base + 0x139f8500 &&
                    players[0].carriedItem == base + 0x1020287c && found.size() == 1 && found[0].addressPoint == base + 0x138904b0 &&
                    found[0].typeinfo == base + 0x13891580 &&
                    found[0].slot30 == base + 0x9b7f63c && found[0].slot31 == base + 0x9b7f6d0;
    munmap(p, size);
    return ok ? 0 : 1;
}
