#include "shrincs_verify.h"
#include "shrincs_internal.h"
#include <stdatomic.h>

#if defined(__x86_64__)
#include <cpuid.h>
#elif defined(__aarch64__) && defined(__linux__)
#include <asm/hwcap.h>
#include <sys/auxv.h>
#elif defined(__aarch64__) && defined(__APPLE__)
#include <sys/sysctl.h>
#endif

static const shrincs_verify_fn verifiers[SHRINCS_BACKEND_COUNT] = {
    [SHRINCS_BACKEND_SCALAR] = shrincs_verify_scalar,
#if defined(__x86_64__)
    [SHRINCS_BACKEND_AVX2] = shrincs_verify_avx2,
    [SHRINCS_BACKEND_SHANI] = shrincs_verify_shani,
    [SHRINCS_BACKEND_AVX512_SHANI] = shrincs_verify_avx512_shani,
#elif defined(__aarch64__)
    [SHRINCS_BACKEND_ARM_SHA256] = shrincs_verify_arm_sha256,
#endif
};

#define BACKEND_BIT(b) (1u << (b))

#if defined(__x86_64__)
static uint64_t read_xcr0(void) {
    uint32_t eax, edx;
    __asm__ volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0));
    return ((uint64_t)edx << 32) | eax;
}
#endif

static unsigned detect_backends(void) {
    unsigned mask = BACKEND_BIT(SHRINCS_BACKEND_AUTO) | BACKEND_BIT(SHRINCS_BACKEND_SCALAR);
#if defined(__x86_64__)
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    unsigned int max_leaf = __get_cpuid_max(0, NULL);

    int os_avx = 0;
    int os_avx512 = 0;
    int popcnt = 0;
    if (max_leaf >= 1) {
        __cpuid(1, eax, ebx, ecx, edx);
        popcnt = (ecx >> 23) & 1;
        int osxsave = (ecx >> 27) & 1;
        if (osxsave) {
            uint64_t xcr0 = read_xcr0();
            os_avx = ((xcr0 & 0x6ULL) == 0x6ULL);
            os_avx512 = ((xcr0 & 0xe6ULL) == 0xe6ULL);
        }
    }

    if (max_leaf >= 7) {
        __cpuid_count(7, 0, eax, ebx, ecx, edx);
        int bmi1     = (ebx >> 3) & 1;
        int avx2     = (ebx >> 5) & 1;
        int bmi2     = (ebx >> 8) & 1;
        int shani    = (ebx >> 29) & 1;
        int avx512f     = (ebx >> 16) & 1;
        int avx512dq    = (ebx >> 17) & 1;
        int avx512bw    = (ebx >> 30) & 1;
        int avx512vl    = (ebx >> 31) & 1;
        int avx512vbmi2 = (ecx >> 6)  & 1;

        /* The avx2 and avx512 objects are built with -mbmi -mbmi2 (and -mpopcnt), and
         * sha256_avx512.S uses blsr, shlx and tzcnt, so both need BMI1/BMI2 as well. */
        if (os_avx && avx2 && bmi1 && bmi2) mask |= BACKEND_BIT(SHRINCS_BACKEND_AVX2);
        if (shani) mask |= BACKEND_BIT(SHRINCS_BACKEND_SHANI);
        if (shani && os_avx512 && avx512f && avx512dq && avx512bw && avx512vl && avx512vbmi2
            && bmi1 && bmi2 && popcnt)
            mask |= BACKEND_BIT(SHRINCS_BACKEND_AVX512_SHANI);
    }
#elif defined(__aarch64__) && defined(__linux__)
    if (getauxval(AT_HWCAP) & HWCAP_SHA2)
        mask |= BACKEND_BIT(SHRINCS_BACKEND_ARM_SHA256);
#elif defined(__aarch64__) && defined(__APPLE__)
    int sha256 = 0;
    size_t len = sizeof(sha256);
    if (sysctlbyname("hw.optional.arm.FEAT_SHA256", &sha256, &len, NULL, 0) == 0 && sha256)
        mask |= BACKEND_BIT(SHRINCS_BACKEND_ARM_SHA256);
#endif
    return mask;
}

static unsigned supported_backends(void) {
    /* The mask is the entire cache. Concurrent first callers can compute it independently. */
    static atomic_uint cached;
    unsigned mask = atomic_load_explicit(&cached, memory_order_relaxed);
    if (!mask) {
        mask = detect_backends();
        atomic_store_explicit(&cached, mask, memory_order_relaxed);
    }
    return mask;
}

int shrincs_backend_supported(shrincs_backend_t backend) {
    return (unsigned)backend < SHRINCS_BACKEND_COUNT &&
           (supported_backends() & BACKEND_BIT(backend)) != 0;
}

shrincs_backend_t shrincs_active_backend(void) {
    unsigned mask = supported_backends();
    if (mask & BACKEND_BIT(SHRINCS_BACKEND_ARM_SHA256)) return SHRINCS_BACKEND_ARM_SHA256;
    if (mask & BACKEND_BIT(SHRINCS_BACKEND_AVX512_SHANI)) return SHRINCS_BACKEND_AVX512_SHANI;
    if (mask & BACKEND_BIT(SHRINCS_BACKEND_SHANI)) return SHRINCS_BACKEND_SHANI;
    if (mask & BACKEND_BIT(SHRINCS_BACKEND_AVX2)) return SHRINCS_BACKEND_AVX2;
    return SHRINCS_BACKEND_SCALAR;
}

const char *shrincs_backend_name(shrincs_backend_t backend) {
    switch (backend) {
        case SHRINCS_BACKEND_AUTO:         return "auto";
        case SHRINCS_BACKEND_SCALAR:       return "scalar";
        case SHRINCS_BACKEND_AVX2:         return "avx2";
        case SHRINCS_BACKEND_SHANI:        return "shani";
        case SHRINCS_BACKEND_AVX512_SHANI: return "avx512+shani";
        case SHRINCS_BACKEND_ARM_SHA256:   return "arm-sha256";
        default:                           return "unknown";
    }
}

int shrincs_verify(
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t *pubkey, size_t pubkey_len
) {
    return verifiers[shrincs_active_backend()](message, message_len, signature, signature_len, ctx, ctx_len, pubkey, pubkey_len);
}

int shrincs_verify_with_backend(
    shrincs_backend_t backend,
    const uint8_t *message, size_t message_len,
    const uint8_t *signature, size_t signature_len,
    const uint8_t *ctx, size_t ctx_len,
    const uint8_t *pubkey, size_t pubkey_len
) {
    if (backend == SHRINCS_BACKEND_AUTO) backend = shrincs_active_backend();
    else if (!shrincs_backend_supported(backend)) return -1;
    return verifiers[backend](message, message_len, signature, signature_len, ctx, ctx_len, pubkey, pubkey_len);
}
