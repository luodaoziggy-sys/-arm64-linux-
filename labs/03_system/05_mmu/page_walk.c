#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>
#include <assert.h>

#define PAGE_SIZE 4096U
#define PTE_COUNT 512U
#define PTE_VALID (1ULL << 0)
#define PTE_TYPE (1ULL << 1)
#define PTE_AF (1ULL << 10)
#define PTE_ATTR(n) ((uint64_t)(n) << 2)
#define PTE_ADDR_MASK 0x0000FFFFFFFFF000ULL

/* Four arrays model tables at fictional physical addresses 0x1000..0x4000. */
static uint64_t tables[4][PTE_COUNT];
_Static_assert(sizeof(tables[0]) == PAGE_SIZE, "table size");

static uint64_t get_index(uint64_t va, unsigned int level)
{
    return (va >> (39U - level * 9U)) & 0x1FFU;
}

static uint64_t *get_table(uint64_t pa)
{
    switch (pa) {
    case 0x1000: return tables[0];
    case 0x2000: return tables[1];
    case 0x3000: return tables[2];
    case 0x4000: return tables[3];
    default: return NULL;
    }
}

/* Single mapping only; not a general page allocator. */
static void build_mapping(uint64_t va, uint64_t pa)
{
    for (unsigned int level = 0; level < 3; level++) {
        uint64_t index = get_index(va, level);
        uint64_t next_table = 0x1000ULL * (level + 2U);
        tables[level][index] = next_table | PTE_VALID | PTE_TYPE;
    }
    uint64_t index = get_index(va, 3);
    tables[3][index] = (pa & PTE_ADDR_MASK) | PTE_VALID |
                      PTE_TYPE | PTE_AF | PTE_ATTR(1);
}

/* Only TTBR0-style 48-bit low VA and table/page descriptors. */
static int page_walk(uint64_t root_pa, uint64_t va, uint64_t *pa)
{
    if ((va >> 48) != 0 || pa == NULL)
        return -1;
    uint64_t *table = get_table(root_pa);
    for (unsigned int level = 0; level < 4; level++) {
        if (table == NULL)
            return -1;
        uint64_t index = get_index(va, level);
        uint64_t pte = table[index];
        printf("L%u index=%" PRIu64 " PTE=0x%016" PRIx64 "\n",
               level, index, pte);
        if (!(pte & PTE_VALID) || !(pte & PTE_TYPE))
            return -1;
        uint64_t address = pte & PTE_ADDR_MASK;
        if (level == 3) {
            *pa = address | (va & (PAGE_SIZE - 1U));
            return 0;
        }
        table = get_table(address);
    }
    return -1;
}

int main(void)
{
    uint64_t va = 0x40080000ULL, pa = 0x50000000ULL;
    uint64_t result = 0;
    build_mapping(va, pa);
    printf("Virtual address: 0x%" PRIx64 "\n", va + 0x234);
    int rc = page_walk(0x1000, va + 0x234, &result);
    if (rc == 0)
        printf("Physical address: 0x%" PRIx64 "\n", result);
    else
        puts("Translation fault");
    assert(rc == 0 && result == 0x50000234ULL);

    puts("\nUnmapped address test:");
    rc = page_walk(0x1000, va + PAGE_SIZE, &result);
    if (rc != 0)
        puts("Translation fault");
    assert(rc != 0);

    /* Additional checks: invalid root, unsupported VA, page boundaries. */
    assert(page_walk(0x9000, va, &result) != 0);
    assert(page_walk(0x1000, 0xFFFF000040080000ULL, &result) != 0);
    assert(page_walk(0x1000, va, &result) == 0 && result == pa);
    assert(page_walk(0x1000, va + 4095, &result) == 0 && result == pa + 4095);
    puts("Page walk tests: PASS");
    return 0;
}
