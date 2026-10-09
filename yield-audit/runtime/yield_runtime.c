#include "yield_runtime.h"

static int span(uint32_t base, uint32_t size)
{
    return base && size && (uint64_t)base + size <= (UINT64_C(1) << 32);
}

static int overlap(uint32_t a, uint32_t asize, uint32_t b, uint32_t bsize)
{
    return (uint64_t)a < (uint64_t)b + bsize && (uint64_t)b < (uint64_t)a + asize;
}

static int image_overlap(const YieldImage *image, uint32_t base, uint32_t size)
{
    return overlap(image->text_address, image->text_size, base, size) ||
           overlap(image->data_address, image->data_size, base, size);
}

int yield_prepare_runtime(const YieldImage *threadmgr, const YieldImage *intrmgr,
                           uint32_t destination, uint32_t equal_selector, uint32_t proxies,
                           YieldBuildWorkspace *workspace, YieldPrepared *prepared)
{
    if (!prepared)
        return YBUILD_BAD_DESTINATION;
    *prepared = (YieldPrepared){0};
    if (!threadmgr || !intrmgr || !workspace || !threadmgr->text || !intrmgr->text ||
        threadmgr->text_size < 4U || intrmgr->text_size < 4U ||
        !span(threadmgr->text_address, threadmgr->text_size) ||
        !span(threadmgr->data_address, threadmgr->data_size) ||
        !span(intrmgr->text_address, intrmgr->text_size) ||
        !span(intrmgr->data_address, intrmgr->data_size))
        return YBUILD_BAD_IMAGE;
    if (image_overlap(threadmgr, intrmgr->text_address, intrmgr->text_size) ||
        image_overlap(threadmgr, intrmgr->data_address, intrmgr->data_size))
        return YBUILD_BAD_IMAGE;
    uint32_t helper = equal_selector & ~1U;
    if (!span(destination, YIELD_MAX_CODE) || (destination & 63U) ||
        equal_selector <= 1 || !(equal_selector & 1U) || !span(helper, 2) ||
        !span(proxies, 4U * 0xC0U) || (proxies & 63U) ||
        image_overlap(threadmgr, destination, YIELD_MAX_CODE) ||
        image_overlap(intrmgr, destination, YIELD_MAX_CODE) ||
        image_overlap(threadmgr, proxies, 4U * 0xC0U) ||
        image_overlap(intrmgr, proxies, 4U * 0xC0U) ||
        image_overlap(threadmgr, helper, 2) || image_overlap(intrmgr, helper, 2) ||
        overlap(destination, YIELD_MAX_CODE, proxies, 4U * 0xC0U) ||
        overlap(destination, YIELD_MAX_CODE, helper, 2) ||
        overlap(proxies, 4U * 0xC0U, helper, 2))
        return YBUILD_BAD_DESTINATION;

    const YieldSwitchProfile *selected = NULL;
    for (size_t i = 0; i < yield_switch_profile_count; ++i) {
        const YieldSwitchProfile *candidate = &yield_switch_profiles[i];
        if (yield_validate_image(threadmgr, &candidate->image, workspace) == YBUILD_OK) {
            if (selected)
                return YBUILD_UNSUPPORTED;
            selected = candidate;
        }
    }
    if (!selected)
        return YBUILD_UNSUPPORTED;
    const YieldContextProfile *context = NULL;
    for (size_t i = 0; i < yield_context_profile_count; ++i) {
        const YieldContextProfile *candidate = &yield_context_profiles[i];
        if (candidate->image.id == selected->image.id &&
            yield_validate_image(intrmgr, &candidate->image, workspace) == YBUILD_OK) {
            if (context)
                return YBUILD_UNSUPPORTED;
            context = candidate;
        }
    }
    if (!context || selected->cpu_id_offset > threadmgr->text_size - 4U ||
        context->save_offset > intrmgr->text_size - 4U ||
        context->restore_offset > intrmgr->text_size - 4U ||
        (selected->cpu_id_offset & 3U) || (context->save_offset & 3U) ||
        (context->restore_offset & 3U))
        return YBUILD_UNSUPPORTED;

    uint32_t code_size = 0;
    int result = yield_build_switch(threadmgr, selected, destination, equal_selector, workspace, &code_size);
    if (result)
        return result;
    YieldPrepared candidate = {0};
    candidate.entry.abi = YIELD_ENTRY_ABI;
    candidate.entry.save_context = intrmgr->text_address + context->save_offset;
    candidate.entry.private_switch = destination | 1U;
    candidate.entry.restore_context = intrmgr->text_address + context->restore_offset;
    candidate.selector_bindings[1] = (threadmgr->text_address + selected->selector_offset) | 1U;
    candidate.selector_bindings[3] = proxies;
    candidate.selector_bindings[4] = threadmgr->text_address + selected->cpu_id_offset;
    candidate.profile = selected->image.id;
    candidate.code_size = code_size;
    *prepared = candidate;
    return YBUILD_OK;
}
