#include "yield_builder.h"

static uint16_t u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)p[1] << 8);
}

static uint32_t u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static void put32(uint8_t *p, uint32_t value)
{
    put16(p, (uint16_t)value);
    put16(p + 2, (uint16_t)(value >> 16));
}

static uint32_t rotate(uint32_t value, unsigned count)
{
    return value >> count | value << (32U - count);
}

static void sha_block(uint32_t state[8], const uint8_t block[64])
{
    static const uint32_t constants[64] = {
        0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,0x923f82a4U,0xab1c5ed5U,
        0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,
        0xe49b69c1U,0xefbe4786U,0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
        0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,0x06ca6351U,0x14292967U,
        0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,
        0xa2bfe8a1U,0xa81a664bU,0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
        0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,0x5b9cca4fU,0x682e6ff3U,
        0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U
    };
    uint32_t words[64];
    for (unsigned i = 0; i < 16; ++i)
        words[i] = (uint32_t)block[4*i] << 24 | (uint32_t)block[4*i+1] << 16 |
                   (uint32_t)block[4*i+2] << 8 | block[4*i+3];
    for (unsigned i = 16; i < 64; ++i) {
        uint32_t a = words[i-15], b = words[i-2];
        words[i] = words[i-16] + (rotate(a,7) ^ rotate(a,18) ^ (a >> 3)) +
                   words[i-7] + (rotate(b,17) ^ rotate(b,19) ^ (b >> 10));
    }
    uint32_t a=state[0], b=state[1], c=state[2], d=state[3];
    uint32_t e=state[4], f=state[5], g=state[6], h=state[7];
    for (unsigned i = 0; i < 64; ++i) {
        uint32_t t1 = h + (rotate(e,6) ^ rotate(e,11) ^ rotate(e,25)) +
                      ((e & f) ^ (~e & g)) + constants[i] + words[i];
        uint32_t t2 = (rotate(a,2) ^ rotate(a,13) ^ rotate(a,22)) +
                      ((a & b) ^ (a & c) ^ (b & c));
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    state[0]+=a; state[1]+=b; state[2]+=c; state[3]+=d;
    state[4]+=e; state[5]+=f; state[6]+=g; state[7]+=h;
}

void yield_sha256(const uint8_t *bytes, size_t length, uint8_t digest[32])
{
    uint32_t state[8] = {0x6a09e667U,0xbb67ae85U,0x3c6ef372U,0xa54ff53aU,
                         0x510e527fU,0x9b05688cU,0x1f83d9abU,0x5be0cd19U};
    uint8_t block[64] = {0};
    uint64_t bits = (uint64_t)length * 8U;
    while (length >= 64) {
        sha_block(state, bytes);
        bytes += 64;
        length -= 64;
    }
    for (size_t i = 0; i < length; ++i)
        block[i] = bytes[i];
    block[length] = 0x80;
    if (length >= 56) {
        sha_block(state, block);
        for (unsigned i = 0; i < 64; ++i)
            block[i] = 0;
    }
    for (unsigned i = 0; i < 8; ++i)
        block[63-i] = (uint8_t)(bits >> (8*i));
    sha_block(state, block);
    for (unsigned i = 0; i < 32; ++i)
        digest[i] = (uint8_t)(state[i/4] >> (24-8*(i%4)));
}

static int valid_image(const YieldImage *image)
{
    if (!image || !image->text || !image->text_address || !image->data_address ||
        !image->text_size || !image->data_size ||
        (image->text_address & 3U) || (image->data_address & 3U))
        return 0;
    uint64_t text_end = (uint64_t)image->text_address + image->text_size;
    uint64_t data_end = (uint64_t)image->data_address + image->data_size;
    return text_end <= (UINT64_C(1) << 32) && data_end <= (UINT64_C(1) << 32) &&
           (text_end <= image->data_address || data_end <= image->text_address);
}

static uint32_t immediate(const uint8_t *p, unsigned encoding)
{
    if (encoding == YNORM_ARM) {
        uint32_t word = u32(p);
        return (word & 0xFFFU) | ((word >> 4) & 0xF000U);
    }
    uint16_t first = u16(p), second = u16(p + 2);
    return ((uint32_t)(first & 15U) << 12) | ((uint32_t)(first & 0x400U) << 1) |
           ((uint32_t)(second & 0x7000U) >> 4) | (second & 255U);
}

static void erase_immediate(uint8_t *p, unsigned encoding)
{
    if (encoding == YNORM_ARM)
        put32(p, u32(p) & ~UINT32_C(0x000F0FFF));
    else {
        put16(p, u16(p) & (uint16_t)~0x040FU);
        put16(p + 2, u16(p + 2) & (uint16_t)~0x70FFU);
    }
}

int yield_validate_image(const YieldImage *image, const YieldImageProfile *profile,
                         YieldBuildWorkspace *workspace)
{
    if (!valid_image(image) || !workspace)
        return YBUILD_BAD_IMAGE;
    if (!profile || !profile->regions || !profile->region_count || profile->region_count > 32)
        return YBUILD_BAD_PROFILE;
    for (uint32_t r = 0; r < profile->region_count; ++r) {
        const YieldRegion *region = &profile->regions[r];
        if (!region->size || region->size > YIELD_MAX_REGION ||
            region->offset > image->text_size || region->size > image->text_size - region->offset ||
            region->pair_count > 128 || (region->pair_count && !region->pairs))
            return YBUILD_BAD_PROFILE;
        for (uint32_t i = 0; i < region->size; ++i)
            workspace->normalized[i] = image->text[region->offset + i];
        for (uint32_t i = 0; i < region->pair_count; ++i) {
            const YieldAddressPair *pair = &region->pairs[i];
            if (region->size < 4 || pair->low_offset > region->size - 4 ||
                pair->high_offset > region->size - 4 || pair->low_offset == pair->high_offset ||
                pair->segment > 2 || (pair->encoding != YNORM_THUMB && pair->encoding != YNORM_ARM))
                return YBUILD_BAD_PROFILE;
            uint32_t base = pair->segment == 2 ? image->stack_guard_address :
                            pair->segment ? image->data_address : image->text_address;
            uint32_t size = pair->segment == 2 ? 4U :
                            pair->segment ? image->data_size : image->text_size;
            if (!base || (base & 3U) || pair->target_offset >= size ||
                (pair->segment == 2 && pair->target_offset != 0))
                return YBUILD_BAD_IMAGE;
            uint32_t actual = immediate(workspace->normalized + pair->low_offset, pair->encoding) |
                              immediate(workspace->normalized + pair->high_offset, pair->encoding) << 16;
            if (actual != base + pair->target_offset)
                return YBUILD_UNSUPPORTED;
            erase_immediate(workspace->normalized + pair->low_offset, pair->encoding);
            erase_immediate(workspace->normalized + pair->high_offset, pair->encoding);
        }
        uint8_t digest[32];
        yield_sha256(workspace->normalized, region->size, digest);
        uint8_t difference = 0;
        for (unsigned i = 0; i < 32; ++i)
            difference |= digest[i] ^ region->digest[i];
        if (difference)
            return YBUILD_UNSUPPORTED;
    }
    return YBUILD_OK;
}

static int decode_call(const uint8_t *bytes, uint32_t site, uint32_t *target, unsigned *thumb)
{
    uint16_t first = u16(bytes), second = u16(bytes + 2);
    if ((first & 0xF800U) != 0xF000U || (second & 0xC000U) != 0xC000U)
        return 0;
    *thumb = (second >> 12) & 1U;
    if (!*thumb && (second & 1U))
        return 0;
    uint32_t s = (first >> 10) & 1U;
    uint32_t i1 = 1U ^ (((second >> 13) & 1U) ^ s);
    uint32_t i2 = 1U ^ (((second >> 11) & 1U) ^ s);
    uint32_t bits = (s << 24) | (i1 << 23) | (i2 << 22) |
                    ((uint32_t)(first & 0x3FFU) << 12) | ((uint32_t)(second & 0x7FFU) << 1);
    int64_t distance = bits;
    if (s)
        distance -= INT64_C(1) << 25;
    uint32_t base = *thumb ? site + 4U : (site + 4U) & ~3U;
    int64_t address = (int64_t)base + distance;
    if (address < 0 || address > UINT32_MAX)
        return 0;
    *target = (uint32_t)address;
    return 1;
}

static void encode_local_bl(uint8_t *bytes, uint32_t site, uint32_t target)
{
    uint32_t distance = target - site - 4U;
    uint32_t s = (distance >> 24) & 1U;
    uint32_t i1 = (distance >> 23) & 1U, i2 = (distance >> 22) & 1U;
    put16(bytes, (uint16_t)(0xF000U | (s << 10) | ((distance >> 12) & 0x3FFU)));
    put16(bytes + 2, (uint16_t)(0xD000U | ((1U ^ i1 ^ s) << 13) |
                               ((1U ^ i2 ^ s) << 11) | ((distance >> 1) & 0x7FFU)));
}

int yield_build_switch(const YieldImage *image, const YieldSwitchProfile *profile,
                        uint32_t destination, uint32_t equal_selector,
                        YieldBuildWorkspace *workspace, uint32_t *code_size)
{
    if (!code_size)
        return YBUILD_BAD_DESTINATION;
    *code_size = 0;
    if (!profile || !workspace || !profile->calls || !profile->call_count ||
        profile->call_count > YIELD_MAX_CALLS)
        return YBUILD_BAD_PROFILE;
    uint32_t size = YIELD_SWITCH_SIZE + profile->call_count * 8U;
    if (!destination || (destination & 63U) || size > YIELD_MAX_CODE ||
        (uint64_t)destination + YIELD_MAX_CODE > (UINT64_C(1) << 32) ||
        equal_selector <= 1U || !(equal_selector & 1U))
        return YBUILD_BAD_DESTINATION;
    int result = yield_validate_image(image, &profile->image, workspace);
    if (result)
        return result;
    uint64_t end = (uint64_t)destination + YIELD_MAX_CODE;
    if ((destination < (uint64_t)image->text_address + image->text_size && end > image->text_address) ||
        (destination < (uint64_t)image->data_address + image->data_size && end > image->data_address))
        return YBUILD_BAD_DESTINATION;
    if (profile->switch_offset > image->text_size ||
        YIELD_SWITCH_SIZE > image->text_size - profile->switch_offset ||
        profile->tail_offset >= image->text_size || profile->selector_offset >= image->text_size)
        return YBUILD_BAD_PROFILE;
    const uint8_t *source = image->text + profile->switch_offset;
    unsigned selectors = 0, tails = 0;
    for (uint32_t i = 0; i < profile->call_count; ++i) {
        const YieldCall *call = &profile->calls[i];
        if (call->offset > YIELD_SWITCH_SIZE - 4U || (call->offset & 1U) ||
            call->target_offset >= image->text_size || call->replacement > YCALL_TAIL)
            return YBUILD_BAD_PROFILE;
        for (uint32_t j = 0; j < i; ++j)
            if (profile->calls[j].offset == call->offset)
                return YBUILD_BAD_PROFILE;
        uint32_t target;
        unsigned thumb;
        if (!decode_call(source + call->offset, image->text_address + profile->switch_offset + call->offset,
                         &target, &thumb) || target != image->text_address + call->target_offset || thumb != call->thumb)
            return YBUILD_UNSUPPORTED;
        if (call->replacement == YCALL_SELECTOR) {
            if (call->offset != 0x3C4U || call->target_offset != profile->selector_offset)
                return YBUILD_BAD_PROFILE;
            ++selectors;
        } else if (call->replacement == YCALL_TAIL) {
            if ((call->offset != 0x314U && call->offset != 0x434U) || call->target_offset != 0x178CU)
                return YBUILD_BAD_PROFILE;
            ++tails;
        }
    }
    if (selectors != 1 || tails != 2)
        return YBUILD_BAD_PROFILE;
    for (uint32_t i = 0; i < YIELD_SWITCH_SIZE; ++i)
        workspace->code[i] = source[i];
    for (uint32_t i = 0; i < profile->call_count; ++i) {
        const YieldCall *call = &profile->calls[i];
        uint32_t veneer_offset = YIELD_SWITCH_SIZE + i * 8U;
        uint32_t target = (image->text_address + call->target_offset) | call->thumb;
        if (call->replacement == YCALL_SELECTOR)
            target = equal_selector;
        else if (call->replacement == YCALL_TAIL)
            target = (image->text_address + profile->tail_offset) | 1U;
        put32(workspace->code + veneer_offset, UINT32_C(0xF000F8DF));
        put32(workspace->code + veneer_offset + 4U, target);
        encode_local_bl(workspace->code + call->offset, destination + call->offset, destination + veneer_offset);
    }
    *code_size = size;
    return YBUILD_OK;
}
