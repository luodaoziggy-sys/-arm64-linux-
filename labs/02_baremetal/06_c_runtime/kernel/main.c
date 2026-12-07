#include "runtime.h"

#define ERR_MEMSET       (1U << 0)
#define ERR_MEMCPY       (1U << 1)
#define ERR_MOVE_RIGHT   (1U << 2)
#define ERR_MOVE_LEFT    (1U << 3)
#define ERR_MEMCMP       (1U << 4)
#define ERR_STRLEN       (1U << 5)
#define ERR_ZERO_LENGTH  (1U << 6)
#define ERR_RETURN_VALUE (1U << 7)
#define ERR_STRUCT_COPY  (1U << 8)


// 初始化数据
unsigned char source_buffer[8] = {
    0x11, 0x22, 0x33, 0x44,
    0x55, 0x66, 0x77, 0x88
};


// BSS
unsigned char fill_buffer[8];

unsigned char destination_buffer[8];

char move_right[9];

char move_left[9];

volatile uint32_t boot_result;


// 大结构体复制实验
struct Packet
{
    unsigned char payload[1024];
};

struct Packet packet_src;

struct Packet packet_dst;


__attribute__((noinline))
void copy_packet(struct Packet *dst,
                 const struct Packet *src)
{
    *dst = *src;
}


uint32_t kernel_main(void)
{
    uint32_t errors = 0;


    // ==================================
    // Test 1: memset
    // ==================================

    void *result = memset(
        fill_buffer,
        0xA5,
        sizeof(fill_buffer)
    );

    for (size_t i = 0;
         i < sizeof(fill_buffer);
         i++)
    {
        if (fill_buffer[i] != 0xA5)
        {
            errors |= ERR_MEMSET;
        }
    }

    if (result != fill_buffer)
    {
        errors |= ERR_RETURN_VALUE;
    }


    // ==================================
    // Test 2: memcpy
    // ==================================

    result = memcpy(
        destination_buffer,
        source_buffer,
        sizeof(source_buffer)
    );

    for (size_t i = 0;
         i < sizeof(source_buffer);
         i++)
    {
        if (destination_buffer[i] !=
            source_buffer[i])
        {
            errors |= ERR_MEMCPY;
        }
    }

    if (result != destination_buffer)
    {
        errors |= ERR_RETURN_VALUE;
    }


    // ==================================
    // Test 3: memmove 向右移动
    // ==================================

    memcpy(move_right, "ABCDEFGH", 9);

    result = memmove(
        move_right + 2,
        move_right,
        6
    );

    if (memcmp(move_right,
               "ABABCDEF", 9) != 0)
    {
        errors |= ERR_MOVE_RIGHT;
    }

    if (result != move_right + 2)
    {
        errors |= ERR_RETURN_VALUE;
    }


    // ==================================
    // Test 4: memmove 向左移动
    // ==================================

    memcpy(move_left, "ABCDEFGH", 9);

    result = memmove(
        move_left,
        move_left + 2,
        6
    );

    if (memcmp(move_left,
               "CDEFGHGH", 9) != 0)
    {
        errors |= ERR_MOVE_LEFT;
    }

    if (result != move_left)
    {
        errors |= ERR_RETURN_VALUE;
    }


    // ==================================
    // Test 5: memcmp
    // ==================================

    if (memcmp("ABC", "ABC", 3) != 0 ||
        memcmp("ABC", "ABD", 3) >= 0 ||
        memcmp("ABD", "ABC", 3) <= 0)
    {
        errors |= ERR_MEMCMP;
    }


    // ==================================
    // Test 6: strlen
    // ==================================

    if (strlen("ARM64") != 5 ||
        strlen("") != 0)
    {
        errors |= ERR_STRLEN;
    }


    // ==================================
    // Test 7: 零长度操作
    // ==================================

    unsigned char old = fill_buffer[0];

    memset(fill_buffer, 0, 0);

    memcpy(fill_buffer,
           source_buffer,
           0);

    memmove(fill_buffer + 1,
            fill_buffer,
            0);

    if (fill_buffer[0] != old ||
        fill_buffer[1] != 0xA5 ||
        memcmp("A", "B", 0) != 0)
    {
        errors |= ERR_ZERO_LENGTH;
    }


    // ==================================
    // Test 8: 大结构体复制
    // ==================================

    for (size_t i = 0;
         i < sizeof(packet_src.payload);
         i++)
    {
        packet_src.payload[i] =
            (unsigned char)(i & 0xFF);
    }

    copy_packet(&packet_dst, &packet_src);

    if (memcmp(packet_dst.payload,
               packet_src.payload,
               sizeof(packet_src.payload)) != 0)
    {
        errors |= ERR_STRUCT_COPY;
    }


    // 保存最终结果

    boot_result = errors;

    return errors;
}