#!/usr/bin/env python3
# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.
"""Check NIST signature vectors and measure standalone signature operations."""

import argparse
from contextlib import ExitStack, contextmanager
import ctypes as c
import hashlib
import json
from pathlib import Path
from statistics import median
import sys
from time import perf_counter_ns


class OSSLParam(c.Structure):
    _fields_ = [
        ("key", c.c_char_p),
        ("data_type", c.c_uint),
        ("data", c.c_void_p),
        ("data_size", c.c_size_t),
        ("return_size", c.c_size_t),
    ]


class OpenSSL:
    """Minimal OpenSSL 3.5 EVP bindings for this standalone experiment."""

    def __init__(self, library):
        self.lib = c.CDLL(str(library.resolve(strict=True)))
        ptr = c.c_void_p
        text = c.c_char_p
        size = c.c_size_t
        int_ = c.c_int
        param = c.POINTER(OSSLParam)
        size_out = c.POINTER(size)
        ptr_out = c.POINTER(ptr)
        signatures = {
            "OpenSSL_version": (text, int_),
            "OPENSSL_version_major": (c.c_uint,),
            "OPENSSL_version_minor": (c.c_uint,),
            "ERR_clear_error": (None,),
            "ERR_get_error": (c.c_ulong,),
            "ERR_error_string_n": (None, c.c_ulong, ptr, size),
            "OSSL_PARAM_construct_octet_string": (OSSLParam, text, ptr, size),
            "OSSL_PARAM_construct_end": (OSSLParam,),
            "EVP_PKEY_CTX_new_from_name": (ptr, ptr, text, text),
            "EVP_PKEY_CTX_free": (None, ptr),
            "EVP_PKEY_CTX_set_group_name": (int_, ptr, text),
            "EVP_PKEY_keygen_init": (int_, ptr),
            "EVP_PKEY_generate": (int_, ptr, ptr_out),
            "EVP_PKEY_free": (None, ptr),
            "EVP_PKEY_get_size": (int_, ptr),
            "EVP_PKEY_get_octet_string_param": (int_, ptr, text, ptr, size, size_out),
            "EVP_PKEY_fromdata_init": (int_, ptr),
            "EVP_PKEY_fromdata": (int_, ptr, ptr_out, int_, param),
            "EVP_MD_CTX_new": (ptr,),
            "EVP_MD_CTX_free": (None, ptr),
            "EVP_DigestSignInit_ex": (int_, ptr, ptr_out, text, ptr, text, ptr, param),
            "EVP_DigestSign": (int_, ptr, ptr, size_out, ptr, size),
            "EVP_DigestVerifyInit_ex": (int_, ptr, ptr_out, text, ptr, text, ptr, param),
            "EVP_DigestVerify": (int_, ptr, ptr, size, ptr, size),
        }
        for name, (result_type, *args) in signatures.items():
            function = getattr(self.lib, name)
            function.argtypes = args
            function.restype = result_type
        if self.lib.OPENSSL_version_major() != 3 or self.lib.OPENSSL_version_minor() < 5:
            raise ValueError("OpenSSL 3.5 or a later 3.x release is required")

    def require(self, success, operation):
        if success:
            return
        errors = []
        buffer = c.create_string_buffer(256)
        while error := self.lib.ERR_get_error():
            self.lib.ERR_error_string_n(error, buffer, len(buffer))
            errors.append(buffer.value.decode("ascii", errors="replace"))
        raise RuntimeError(f"{operation} failed ({' | '.join(errors) or 'no OpenSSL error'})")

    @contextmanager
    def owned(self, resource, free, operation):
        self.require(resource, operation)
        try:
            yield resource
        finally:
            free(resource)

    def params(self, name, value):
        end = self.lib.OSSL_PARAM_construct_end()
        if value is None:
            return (OSSLParam * 1)(end)
        return (OSSLParam * 2)(self.lib.OSSL_PARAM_construct_octet_string(name, value, len(value)), end)

    @contextmanager
    def generate(self, algorithm):
        name = b"EC" if algorithm == "secp256k1" else algorithm.encode("ascii")
        context = self.lib.EVP_PKEY_CTX_new_from_name(None, name, b"provider=default")
        with self.owned(context, self.lib.EVP_PKEY_CTX_free, "new key generation context"):
            self.require(self.lib.EVP_PKEY_keygen_init(context) == 1, "key generation init")
            if algorithm == "secp256k1":
                self.require(self.lib.EVP_PKEY_CTX_set_group_name(context, b"secp256k1") == 1, "set EC group")
            key = c.c_void_p()
            self.require(self.lib.EVP_PKEY_generate(context, c.byref(key)) == 1, "key generation")
        with self.owned(key, self.lib.EVP_PKEY_free, "key generation result"):
            yield key

    @contextmanager
    def import_public(self, algorithm, public_key):
        # EVP_PKEY_PUBLIC_KEY = OSSL_KEYMGMT_SELECT_ALL_PARAMETERS | OSSL_KEYMGMT_SELECT_PUBLIC_KEY.
        select_public_key = 0x86
        params = self.params(b"pub", public_key)
        context = self.lib.EVP_PKEY_CTX_new_from_name(None, algorithm.encode("ascii"), b"provider=default")
        with self.owned(context, self.lib.EVP_PKEY_CTX_free, "new import context"):
            self.require(self.lib.EVP_PKEY_fromdata_init(context) == 1, "public key import init")
            key = c.c_void_p()
            self.require(self.lib.EVP_PKEY_fromdata(context, c.byref(key), select_public_key, params) == 1,
                         "public key import")
        with self.owned(key, self.lib.EVP_PKEY_free, "public key import result"):
            yield key

    def public_bytes(self, key, size):
        buffer = c.create_string_buffer(size)
        length = c.c_size_t()
        self.require(self.lib.EVP_PKEY_get_octet_string_param(key, b"pub", buffer, size, c.byref(length)) == 1,
                     "public key export")
        self.require(length.value == size, "public key length")
        return buffer.raw

    def sign(self, key, message, context=None, digest=None):
        self.lib.ERR_clear_error()
        params = self.params(b"context-string", context)
        with self.owned(self.lib.EVP_MD_CTX_new(), self.lib.EVP_MD_CTX_free, "new signing context") as md_ctx:
            self.require(self.lib.EVP_DigestSignInit_ex(md_ctx, None, digest, None, b"provider=default", key, params) == 1,
                         "signing init")
            size = self.lib.EVP_PKEY_get_size(key)
            self.require(size > 0, "signature buffer size")
            buffer = c.create_string_buffer(size)
            length = c.c_size_t(size)
            self.require(self.lib.EVP_DigestSign(md_ctx, buffer, c.byref(length), message, len(message)) == 1,
                         "signature generation")
        return buffer.raw[:length.value]

    def verify(self, key, message, signature, context=None, digest=None):
        self.lib.ERR_clear_error()
        params = self.params(b"context-string", context)
        with self.owned(self.lib.EVP_MD_CTX_new(), self.lib.EVP_MD_CTX_free, "new verification context") as md_ctx:
            self.require(self.lib.EVP_DigestVerifyInit_ex(md_ctx, None, digest, None, b"provider=default", key, params) == 1,
                         "verification init")
            result = self.lib.EVP_DigestVerify(md_ctx, signature, len(signature), message, len(message))
            self.require(result in (0, 1), "signature verification")
        return result == 1


VECTOR_FILES = {
    "ML-DSA-sigVer-FIPS204": (
        (3233913, "c079f98addbde09bb8a577fa37683fa592a32e82ea116f1de21c91eda8c8c9bb"),
        (13956, "09404115e6ae01df4d7da39d26923f5e7d0f4f4aa8337968e06151ec322e4013"),
    ),
    "SLH-DSA-sigVer-FIPS205": (
        (30579590, "42c00dcb860901b310ab6b3b3e25c6cb18d473306cb6a173a8675e93c88245ad"),
        (39216, "f7a5744806df55bd603fbefc637f438756246f963cd5160c5596ec3c7919d3fe"),
    ),
}

ML_DSA_SIZES = {
    "ML-DSA-44": (1312, 2420),
    "ML-DSA-65": (1952, 3309),
    "ML-DSA-87": (2592, 4627),
}


class ReferenceVerifiers:
    """Optional differential checks against the portable C implementations."""

    def __init__(self, directory):
        suffix = {"win32": ".dll", "darwin": ".dylib"}.get(sys.platform, ".so")
        self.lattice = {}
        for algorithm in ML_DSA_SIZES:
            level = algorithm.removeprefix("ML-DSA-")
            library = c.CDLL(str((directory / f"mldsa{level}{suffix}").resolve(strict=True)))
            library.pq_bench_verify.argtypes = [c.c_void_p, c.c_void_p, c.c_size_t, c.c_void_p, c.c_size_t, c.c_void_p]
            library.pq_bench_verify.restype = c.c_int
            self.lattice[algorithm] = library
        self.hash_based = c.CDLL(str((directory / f"slhdsa{suffix}").resolve(strict=True)))
        self.hash_based.slh_pk_sz.argtypes = self.hash_based.slh_sig_sz.argtypes = [c.c_void_p]
        self.hash_based.slh_pk_sz.restype = self.hash_based.slh_sig_sz.restype = c.c_size_t
        self.hash_based.slh_verify.argtypes = [c.c_void_p, c.c_size_t, c.c_void_p, c.c_size_t,
                                              c.c_void_p, c.c_size_t, c.c_void_p, c.c_void_p]
        self.hash_based.slh_verify.restype = c.c_int

    def verify(self, algorithm, message, signature, public_key, context):
        lengths = len(public_key), len(signature)
        if algorithm in self.lattice:
            # The mldsa-native verify API requires fixed-size buffers and a context of at most 255 bytes.
            if lengths != ML_DSA_SIZES[algorithm] or len(context) > 255:
                return False
            verify = self.lattice[algorithm].pq_bench_verify
            result = verify(signature, message, len(message), context, len(context), public_key)
            if result not in (0, -6):  # 0 is success, -6 is MLD_ERR_INVALID_SIGNATURE.
                raise RuntimeError(f"Unexpected mldsa-native verification result {result}")
            return result == 0

        param_name = algorithm.lower().replace("-", "_")
        param_address = c.addressof(c.c_ubyte.in_dll(self.hash_based, param_name))
        if lengths != (self.hash_based.slh_pk_sz(param_address), self.hash_based.slh_sig_sz(param_address)):
            return False
        result = self.hash_based.slh_verify(message, len(message), signature, len(signature),
                                            context, len(context), public_key, param_address)
        if result not in (0, 1):
            raise RuntimeError(f"Unexpected slhdsa-c verification result {result}")
        return result == 1


def load_vectors(path, size, digest):
    with path.open("rb") as vector_file:
        payload = vector_file.read(size + 1)
    if len(payload) != size:
        raise ValueError(f"Unexpected file length for {path}")
    if hashlib.sha256(payload).hexdigest() != digest:
        raise ValueError(f"Unexpected SHA256 for {path}")
    return json.loads(payload)["testGroups"]


def check_vectors(openssl, root, reference):
    summary = {}
    for directory, (prompt, results_file) in VECTOR_FILES.items():
        prompts = load_vectors(root / directory / "prompt.json", *prompt)
        results = load_vectors(root / directory / "expectedResults.json", *results_file)
        expected = {group["tgId"]: {test["tcId"]: test["testPassed"] for test in group["tests"]} for group in results}
        for group in prompts:
            if group["signatureInterface"] != "external" or group.get("preHash") != "pure":
                continue
            algorithm = group["parameterSet"]
            valid = invalid = 0
            for test in group["tests"]:
                message, signature, public_key, context = (
                    bytes.fromhex(test[field]) for field in ("message", "signature", "pk", "context")
                )
                with openssl.import_public(algorithm, public_key) as key:
                    actual = openssl.verify(key, message, signature, context)
                if actual != expected[group["tgId"]][test["tcId"]]:
                    raise ValueError(f"{algorithm} ACVP group {group['tgId']} case {test['tcId']} disagrees with NIST")
                if reference is not None and actual != reference.verify(algorithm, message, signature, public_key, context):
                    raise ValueError(f"{algorithm} ACVP group {group['tgId']} case {test['tcId']} disagrees with the reference")
                valid += int(actual)
                invalid += int(not actual)
            summary[algorithm] = {"valid": valid, "invalid": invalid}
    return summary


BENCHMARK_SIZES = {
    **ML_DSA_SIZES,
    "SLH-DSA-SHA2-128s": (32, 7856),
    "SLH-DSA-SHA2-192s": (48, 16224),
    "SLH-DSA-SHA2-256s": (64, 29792),
    "SLH-DSA-SHA2-256f": (64, 49856),
}
BENCHMARK_MESSAGE = hashlib.sha512(b"Bitcoin Core signature benchmark message v1").digest()


def context_for(algorithm):
    return b"Bitcoin Core offline benchmark v1/" + algorithm.encode("ascii")


def alter(data):
    return data[:-1] + bytes([data[-1] ^ 1])


def timings(operation, iterations, expected):
    samples = []
    for _ in range(iterations):
        start = perf_counter_ns()
        result = operation()
        samples.append(perf_counter_ns() - start)
        if result != expected:
            raise ValueError("Unexpected result during timing")
    return {"median_us": median(samples) / 1_000, "max_us": max(samples) / 1_000}


def witness_payload_weight(item_lengths):
    # SegWit marker and flag, then a CompactSize item count, followed by the items.
    def compact_size(n):
        if n < 253:
            return 1
        if n < 2**16:
            return 3
        return 5 if n < 2**32 else 9

    return 2 + compact_size(len(item_lengths)) + sum(compact_size(n) + n for n in item_lengths)


def measure_signatures(openssl, algorithm, iterations):
    with ExitStack() as stack:
        private = stack.enter_context(openssl.generate(algorithm))
        if algorithm == "secp256k1":
            public = private
            context = None
            digest = b"SHA256"
            signature_size = None
            witness_weight = None
        else:
            public_size, signature_size = BENCHMARK_SIZES[algorithm]
            public_bytes = openssl.public_bytes(private, public_size)
            public = stack.enter_context(openssl.import_public(algorithm, public_bytes))
            context = context_for(algorithm)
            digest = None
            witness_weight = witness_payload_weight((public_size, signature_size))

        def sign():
            return openssl.sign(private, BENCHMARK_MESSAGE, context, digest)

        def sign_and_check_size():
            generated = sign()
            return len(generated) == signature_size if signature_size is not None else bool(generated)

        signature = sign()
        wrong_message = alter(BENCHMARK_MESSAGE)
        return {
            "sign": timings(sign_and_check_size, iterations, True),
            "verify": timings(lambda: openssl.verify(public, BENCHMARK_MESSAGE, signature, context, digest), iterations, True),
            "wrong_message": timings(lambda: openssl.verify(public, wrong_message, signature, context, digest), iterations, False),
            "witness_only_weight": witness_weight,
        }


def measure_hybrid(openssl, iterations):
    algorithms = ("ML-DSA-87", "SLH-DSA-SHA2-256s")
    with ExitStack() as stack:
        secret_keys = [stack.enter_context(openssl.generate(algorithm)) for algorithm in algorithms]
        raw_keys = [openssl.public_bytes(key, BENCHMARK_SIZES[algorithm][0])
                    for key, algorithm in zip(secret_keys, algorithms, strict=True)]
        public_keys = [stack.enter_context(openssl.import_public(algorithm, raw_key))
                       for algorithm, raw_key in zip(algorithms, raw_keys, strict=True)]
        contexts = [context_for(f"AND/{algorithm}") for algorithm in algorithms]
        prefix = b"Bitcoin Core offline hybrid transcript v1\x00" + b"".join(raw_keys)

        def sign(payload):
            message = hashlib.sha512(prefix + payload).digest()
            return tuple(openssl.sign(key, message, ctx) for key, ctx in zip(secret_keys, contexts, strict=True))

        def verify(payload, signatures, used_contexts=contexts, transcript=prefix):
            sizes = tuple(BENCHMARK_SIZES[algorithm][1] for algorithm in algorithms)
            if tuple(map(len, signatures)) != sizes:
                return False
            message = hashlib.sha512(transcript + payload).digest()
            return all(openssl.verify(key, message, sig, ctx)
                       for key, sig, ctx in zip(public_keys, signatures, used_contexts, strict=True))

        signatures = sign(BENCHMARK_MESSAGE)
        bad_ml = (alter(signatures[0]), signatures[1])
        bad_slh = (signatures[0], alter(signatures[1]))
        rejection_cases = (
            (alter(BENCHMARK_MESSAGE), signatures, contexts, prefix),
            (BENCHMARK_MESSAGE, signatures, list(reversed(contexts)), prefix),
            (BENCHMARK_MESSAGE, signatures, contexts, alter(prefix)),
            (BENCHMARK_MESSAGE, tuple(reversed(signatures)), contexts, prefix),
            (BENCHMARK_MESSAGE, signatures[:1], contexts, prefix),
            (BENCHMARK_MESSAGE, (b"", signatures[1]), contexts, prefix),
            (BENCHMARK_MESSAGE, (signatures[0], b""), contexts, prefix),
        )
        if any(verify(*case) for case in rejection_cases):
            raise ValueError("Hybrid benchmark accepted an invalid signature pair")
        item_lengths = [size for algorithm in algorithms for size in BENCHMARK_SIZES[algorithm]]
        expected_lengths = tuple(BENCHMARK_SIZES[algorithm][1] for algorithm in algorithms)
        return {
            "sign": timings(lambda: tuple(map(len, sign(BENCHMARK_MESSAGE))), iterations, expected_lengths),
            "verify": timings(lambda: verify(BENCHMARK_MESSAGE, signatures), iterations, True),
            "invalid_ml": timings(lambda: verify(BENCHMARK_MESSAGE, bad_ml), iterations, False),
            "invalid_slh": timings(lambda: verify(BENCHMARK_MESSAGE, bad_slh), iterations, False),
            "witness_only_weight": witness_payload_weight(item_lengths),
        }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--library", type=Path, required=True, help="path to trusted OpenSSL 3.5+ libcrypto")
    command = parser.add_subparsers(dest="command", required=True)
    vectors = command.add_parser("vectors", help="verify pure external ML-DSA and SLH-DSA ACVP vectors")
    vectors.add_argument("root", type=Path, help="directory containing the two ACVP vector-set directories")
    vectors.add_argument("--reference", type=Path, help="directory containing locally built portable C reference libraries")
    benchmark = command.add_parser("bench", help="measure signing and verification with ephemeral keys")
    benchmark.add_argument("--iterations", type=int, default=25, help="samples per operation, default 25")
    args = parser.parse_args()
    if args.command == "bench" and args.iterations < 1:
        parser.error("--iterations must be positive")
    try:
        openssl = OpenSSL(args.library)
        result = {"openssl": openssl.lib.OpenSSL_version(0).decode("ascii")}
        if args.command == "vectors":
            reference = ReferenceVerifiers(args.reference) if args.reference is not None else None
            result["reference_verifiers"] = reference is not None
            result["vectors"] = check_vectors(openssl, args.root, reference)
        else:
            result["iterations"] = args.iterations
            result["algorithms"] = {algorithm: measure_signatures(openssl, algorithm, args.iterations)
                                    for algorithm in ("secp256k1", *BENCHMARK_SIZES)}
            result["hybrid"] = measure_hybrid(openssl, args.iterations)
    except (AttributeError, OSError, RuntimeError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
