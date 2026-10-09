#ifndef YIELD_BUILDER_H
#define YIELD_BUILDER_H

#include <stddef.h>
#include <stdint.h>

#define YIELD_MAX_REGION 2048U
#define YIELD_MAX_CODE 4096U
#define YIELD_MAX_CALLS 32U
#define YIELD_SWITCH_SIZE 0x46CU

#define YBUILD_OK 0
#define YBUILD_BAD_IMAGE -20
#define YBUILD_UNSUPPORTED -21
#define YBUILD_BAD_DESTINATION -22
#define YBUILD_BAD_PROFILE -23

#define YNORM_THUMB 1U
#define YNORM_ARM 2U
#define YCALL_NATIVE 0U
#define YCALL_SELECTOR 1U
#define YCALL_TAIL 2U

typedef struct YieldImage {
    const uint8_t *text;
    uint32_t text_address;
    uint32_t text_size;
    uint32_t data_address;
    uint32_t data_size;
    uint32_t stack_guard_address;
} YieldImage;

typedef struct YieldAddressPair {
    uint16_t low_offset;
    uint16_t high_offset;
    uint8_t segment;
    uint8_t encoding;
    uint16_t reserved;
    uint32_t target_offset;
} YieldAddressPair;

typedef struct YieldRegion {
    uint32_t offset;
    uint32_t size;
    uint8_t digest[32];
    const YieldAddressPair *pairs;
    uint32_t pair_count;
} YieldRegion;

typedef struct YieldImageProfile {
    uint32_t id;
    const YieldRegion *regions;
    uint32_t region_count;
} YieldImageProfile;

typedef struct YieldCall {
    uint16_t offset;
    uint8_t thumb;
    uint8_t replacement;
    uint32_t target_offset;
} YieldCall;

typedef struct YieldSwitchProfile {
    YieldImageProfile image;
    uint32_t switch_offset;
    uint32_t selector_offset;
    uint32_t tail_offset;
    uint32_t cpu_id_offset;
    const YieldCall *calls;
    uint32_t call_count;
} YieldSwitchProfile;

typedef struct YieldContextProfile {
    YieldImageProfile image;
    uint32_t save_offset;
    uint32_t restore_offset;
} YieldContextProfile;

typedef struct YieldBuildWorkspace {
    uint8_t normalized[YIELD_MAX_REGION];
    uint8_t code[YIELD_MAX_CODE];
} YieldBuildWorkspace;

void yield_sha256(const uint8_t *bytes, size_t length, uint8_t digest[32]);
int yield_validate_image(const YieldImage *image, const YieldImageProfile *profile,
                         YieldBuildWorkspace *workspace);
int yield_build_switch(const YieldImage *image, const YieldSwitchProfile *profile,
                        uint32_t destination, uint32_t equal_selector,
                        YieldBuildWorkspace *workspace, uint32_t *code_size);

extern const YieldSwitchProfile yield_switch_profiles[];
extern const size_t yield_switch_profile_count;
extern const YieldContextProfile yield_context_profiles[];
extern const size_t yield_context_profile_count;

#endif
