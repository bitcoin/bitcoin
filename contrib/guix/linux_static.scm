;; Copyright (c) The Bitcoin Core developers
;; Distributed under the MIT software license, see the accompanying
;; file COPYING or https://opensource.org/license/mit.

(use-modules (toolchains))

(packages->manifest
 (append
  (let ((target (getenv "HOST")))
    (cond ((or (string-contains target "x86_64-linux-")
               (string-contains target "aarch64-linux-"))
           (list (make-bitcoin-cross-toolchain target
                                               #:base-libc glibc-2.44
                                               #:base-gcc linux-base-gcc-minimal)))
          ((string-contains target "-linux-")
           (list (make-bitcoin-cross-toolchain target
                                               #:base-gcc linux-base-gcc-minimal)))
          (else '())))))
