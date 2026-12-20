# libsecp521r1: build, test, and benchmark with a C compiler and GNU make.
#
#   make                       build libsecp521r1.a, tests, and benchmarks
#   make check                 run every test (core, verify, exhaustive, link, headers, exports)
#   make check-ctime           run constant-time tests under Valgrind
#   make check-exhaustive-orders  run true EXHAUSTIVE_TEST_ORDER={7,17,61} builds
#   make check-fuzz            run standalone ASan/UBSan fuzzer (4000 inputs)
#   make bench                 run tests, then apples-to-apples benchmarks vs secp256k1
#   make precompute            regenerate precomputed_ecmult*.c tables
#   ./bench.sh                 run benchmarks + machine details into one shareable report

CC ?= cc
AR ?= ar
NM ?= nm
CFLAGS ?= -O2
ECMULT_WINDOW_SIZE ?= 13
B = build

WARN = -std=c89 -pedantic -Wall -Wextra -Wno-long-long -Wno-unused-function
P521_MODULES ?= -DENABLE_MODULE_ECDH -DENABLE_MODULE_RECOVERY -DENABLE_MODULE_EXTRAKEYS -DENABLE_MODULE_HD -DENABLE_MODULE_SCHNORRSIG -DENABLE_MODULE_MUSIG -DENABLE_MODULE_SILENTPAYMENTS -DENABLE_MODULE_ELLSQ
DEFS = -DECMULT_WINDOW_SIZE=$(ECMULT_WINDOW_SIZE) $(P521_MODULES)
P521INC = -Iinclude -Isrc -I../src
SECPFLAGS = -DENABLE_MODULE_EXTRAKEYS -DENABLE_MODULE_SCHNORRSIG -I../include -I../src -Wno-overlength-strings
RUN_PREFIX := $(if $(filter /%,$(B)),,./)

# On x86-64, upstream libsecp256k1 uses its x86-64 assembly by default
# (skip under sanitizers or widemul overrides to avoid register-pressure / mismatch).
ARCH := $(shell $(CC) -dumpmachine 2>/dev/null || uname -m)
ifneq ($(findstring x86_64,$(ARCH))$(findstring amd64,$(ARCH)),)
ifeq ($(findstring USE_FORCE_WIDEMUL_,$(CFLAGS)),)
ifeq ($(findstring -fsanitize=,$(CFLAGS)),)
SECPFLAGS += -DUSE_ASM_X86_64
endif
endif
endif

P521_DEPS = src/*.h src/curves/*.h src/testdata/*.h src/modules/*/*.h include/*.h ../src/*.h
SECP_DEPS = ../include/*.h ../src/*.h ../src/modules/*/*.h
TESTS = $(B)/test_core $(B)/test_core_verify \
        $(B)/test_verify $(B)/test_verify_verify \
        $(B)/test_exhaustive $(B)/test_exhaustive_verify \
        $(B)/test_link

all: $(B)/libsecp521r1.a $(TESTS) $(B)/verify_bench $(B)/fe_bench

$(B)/.dir:
	mkdir -p $(B)
	touch $@

BUILD_FLAGS := $(strip $(CC) | $(CFLAGS) | $(CPPFLAGS) | $(DEFS) | $(SECPFLAGS))
OLD_FLAGS := $(shell cat $(B)/.flags 2>/dev/null)
ifneq ($(BUILD_FLAGS),$(OLD_FLAGS))
$(B)/.flags: FORCE
endif
SQUOTE := '
$(B)/.flags: $(B)/.dir
	@printf '%s\n' '$(subst $(SQUOTE),$(SQUOTE)\$(SQUOTE)$(SQUOTE),$(BUILD_FLAGS))' > $@

# ---- Libraries -------------------------------------------------------------

ifeq ($(ECMULT_WINDOW_SIZE),13)
PRECOMPUTED_ECMULT_C = src/precomputed_ecmult.c
else
PRECOMPUTED_ECMULT_C = $(B)/precomputed_ecmult.c
$(B)/precomputed_ecmult.c: $(B)/precompute_ecmult
	$(RUN_PREFIX)$(B)/precompute_ecmult $@
endif

$(B)/secp521r1.o: src/secp521r1.c $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(DEFS) $(P521INC) -c src/secp521r1.c -o $@
$(B)/precomputed_ecmult.o: $(PRECOMPUTED_ECMULT_C) $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(DEFS) $(P521INC) -c $(PRECOMPUTED_ECMULT_C) -o $@
$(B)/precomputed_ecmult_gen.o: src/precomputed_ecmult_gen.c $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(DEFS) $(P521INC) -c src/precomputed_ecmult_gen.c -o $@
P521_PRE_OBJS = $(B)/precomputed_ecmult.o $(B)/precomputed_ecmult_gen.o

$(B)/libsecp521r1.a: $(B)/secp521r1.o $(P521_PRE_OBJS)
	rm -f $@
	$(AR) rcs $@ $(B)/secp521r1.o $(P521_PRE_OBJS)

$(B)/precompute_ecmult: src/precompute_ecmult.c $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(DEFS) -DVERIFY $(P521INC) src/precompute_ecmult.c -o $@
$(B)/precompute_ecmult_gen: src/precompute_ecmult_gen.c $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(DEFS) -DVERIFY $(P521INC) src/precompute_ecmult_gen.c -o $@

precompute: $(B)/precompute_ecmult $(B)/precompute_ecmult_gen
ifeq ($(ECMULT_WINDOW_SIZE),13)
	$(RUN_PREFIX)$(B)/precompute_ecmult
	$(RUN_PREFIX)$(B)/precompute_ecmult_gen
else
	$(RUN_PREFIX)$(B)/precompute_ecmult $(B)/precomputed_ecmult.c
	@echo "Generated $(B)/precomputed_ecmult.c for ECMULT_WINDOW_SIZE=$(ECMULT_WINDOW_SIZE) (tracked src/precomputed_ecmult.c left untouched)."
endif

$(B)/secp256k1.o: ../src/secp256k1.c $(SECP_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(SECPFLAGS) -DECMULT_WINDOW_SIZE=15 -c ../src/secp256k1.c -o $@
$(B)/secp_precomputed_ecmult.o: ../src/precomputed_ecmult.c $(SECP_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(SECPFLAGS) -DECMULT_WINDOW_SIZE=15 -c ../src/precomputed_ecmult.c -o $@
$(B)/secp_precomputed_ecmult_gen.o: ../src/precomputed_ecmult_gen.c $(SECP_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(SECPFLAGS) -c ../src/precomputed_ecmult_gen.c -o $@
SECP_OBJS = $(B)/secp256k1.o $(B)/secp_precomputed_ecmult.o $(B)/secp_precomputed_ecmult_gen.o

# ---- Tests -----------------------------------------------------------------

$(B)/test_core: src/tests.c $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(P521INC) src/tests.c -o $@
$(B)/test_core_verify: src/tests.c $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) -DVERIFY $(P521INC) src/tests.c -o $@

$(B)/test_verify: src/test_verify.c $(B)/libsecp521r1.a $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(DEFS) -DSECP521R1_STATIC $(P521INC) src/test_verify.c $(B)/libsecp521r1.a -o $@
$(B)/test_verify_verify: src/test_verify.c src/secp521r1.c $(P521_PRE_OBJS) $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(DEFS) -DVERIFY -DSECP521R1_STATIC $(P521INC) src/test_verify.c src/secp521r1.c $(P521_PRE_OBJS) -o $@

$(B)/test_exhaustive: src/tests_exhaustive.c $(P521_PRE_OBJS) $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(DEFS) $(P521INC) src/tests_exhaustive.c $(P521_PRE_OBJS) -o $@
$(B)/test_exhaustive_verify: src/tests_exhaustive.c $(P521_PRE_OBJS) $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(DEFS) -DVERIFY $(P521INC) src/tests_exhaustive.c $(P521_PRE_OBJS) -o $@

$(B)/test_link: src/test_link.c $(B)/libsecp521r1.a $(SECP_OBJS) $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(DEFS) -DSECP521R1_STATIC -I../include $(P521INC) src/test_link.c $(B)/libsecp521r1.a $(SECP_OBJS) -o $@

$(B)/ctime_tests: src/ctime_tests.c $(P521_PRE_OBJS) $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(DEFS) -DVALGRIND $(P521INC) src/ctime_tests.c $(P521_PRE_OBJS) -o $@

check-ctime: $(B)/ctime_tests
	valgrind --error-exitcode=42 $(RUN_PREFIX)$(B)/ctime_tests

check-exhaustive-orders: $(B)/.flags
	@for o in 7 17 61; do \
	  $(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(DEFS) -DVERIFY -DEXHAUSTIVE_TEST_ORDER=$$o $(P521INC) src/tests_exhaustive.c src/precomputed_ecmult.c src/precomputed_ecmult_gen.c -o $(B)/test_ex_ord_$$o || exit 1; \
	  $(RUN_PREFIX)$(B)/test_ex_ord_$$o || exit 1; \
	done
	@echo "check-exhaustive-orders: orders 7, 17, 61 ALL PASSED"

LIBFUZZER_CC ?= clang

$(B)/fuzz_p521: fuzz/fuzz_p521.c $(PRECOMPUTED_ECMULT_C) $(B)/libsecp521r1.a $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer $(CPPFLAGS) $(WARN) $(DEFS) -DSECP521R1_STATIC -DFUZZ_STANDALONE $(P521INC) fuzz/fuzz_p521.c src/secp521r1.c $(PRECOMPUTED_ECMULT_C) src/precomputed_ecmult_gen.c -o $@

check-fuzz: $(B)/fuzz_p521
	UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 $(RUN_PREFIX)$(B)/fuzz_p521

$(B)/fuzz_p521_libfuzzer: fuzz/fuzz_p521.c $(PRECOMPUTED_ECMULT_C) $(P521_DEPS) $(B)/.flags
	$(LIBFUZZER_CC) $(CFLAGS) -g -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer $(CPPFLAGS) $(WARN) $(DEFS) -DSECP521R1_STATIC $(P521INC) fuzz/fuzz_p521.c src/secp521r1.c $(PRECOMPUTED_ECMULT_C) src/precomputed_ecmult_gen.c -o $@

fuzz-libfuzzer: $(B)/fuzz_p521_libfuzzer
	UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 $(RUN_PREFIX)$(B)/fuzz_p521_libfuzzer -runs=5000 -max_len=256

# ---- Benchmarks ------------------------------------------------------------

$(B)/verify_bench_main.o: perf/verify_bench_main.c perf/bench_timer.h $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) -c perf/verify_bench_main.c -o $@
$(B)/verify_bench_secp.o: perf/verify_bench_secp.c perf/bench_timer.h $(SECP_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(SECPFLAGS) -c perf/verify_bench_secp.c -o $@
$(B)/verify_bench_p521.o: perf/verify_bench_p521.c perf/bench_timer.h $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(DEFS) $(P521INC) -c perf/verify_bench_p521.c -o $@
$(B)/verify_bench: $(B)/verify_bench_main.o $(B)/verify_bench_secp.o $(B)/verify_bench_p521.o $(B)/libsecp521r1.a $(SECP_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) $(B)/verify_bench_main.o $(B)/verify_bench_secp.o $(B)/verify_bench_p521.o $(B)/libsecp521r1.a $(SECP_OBJS) -o $@

$(B)/fe_bench_main.o: perf/fe_bench_main.c perf/bench_timer.h $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) -I../src -c perf/fe_bench_main.c -o $@
$(B)/fe_bench_up.o: perf/fe_bench_one.c perf/bench_timer.h $(SECP_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(SECPFLAGS) -DBENCH_UPSTREAM -DBENCH_TAG=upstream -c perf/fe_bench_one.c -o $@
$(B)/fe_bench_p521.o: perf/fe_bench_one.c perf/bench_timer.h $(P521_DEPS) $(B)/.flags
	$(CC) $(CFLAGS) $(CPPFLAGS) $(WARN) $(P521INC) -DBENCH_TAG=p521 -c perf/fe_bench_one.c -o $@
$(B)/fe_bench: $(B)/fe_bench_main.o $(B)/fe_bench_up.o $(B)/fe_bench_p521.o
	$(CC) $(CFLAGS) $(LDFLAGS) $(B)/fe_bench_main.o $(B)/fe_bench_up.o $(B)/fe_bench_p521.o -o $@

check-tests: $(TESTS) $(B)/libsecp521r1.a
	$(RUN_PREFIX)$(B)/test_core 64
	$(RUN_PREFIX)$(B)/test_core_verify 32
	$(RUN_PREFIX)$(B)/test_verify
	$(RUN_PREFIX)$(B)/test_verify_verify
	$(RUN_PREFIX)$(B)/test_exhaustive
	$(RUN_PREFIX)$(B)/test_exhaustive_verify
	$(RUN_PREFIX)$(B)/test_link

check: check-tests
	python3 tools/check_headers.py --check-exports $(NM) $(B)/libsecp521r1.a
	python3 tools/check_upstream_sync.py

bench: check-tests $(B)/verify_bench $(B)/fe_bench
	$(RUN_PREFIX)$(B)/verify_bench
	$(RUN_PREFIX)$(B)/fe_bench

clean:
	rm -rf $(B)

.PHONY: all check check-tests check-ctime check-exhaustive-orders check-fuzz fuzz-libfuzzer bench precompute clean FORCE
