;; Copyright (c) The Bitcoin Core developers
;; Distributed under the MIT software license, see the accompanying
;; file COPYING or https://opensource.org/license/mit.

(use-modules ((gnu packages bash) #:select (bash-minimal))
             ((gnu packages cmake) #:select (cmake-minimal))
             ((gnu packages commencement) #:select (gcc-toolchain-14))
             ((gnu packages compression) #:select (gzip))
             ((gnu packages llvm) #:select (clang-toolchain-19 libcxx lld-19))
             ((gnu packages version-control) #:select (git-minimal))
             (llvm-mingw)
             (toolchains))

(packages->manifest
 (append
  (list ;; The Basics
        bash-minimal
        which
        coreutils-minimal
        ;; File(system) inspection
        grep
        findutils
        ;; File transformation
        patch
        sed
        ;; Compression and archiving
        tar
        gzip
        ;; Build tools
        cmake-minimal
        gnu-make
        ;; Git
        git-minimal)
  (let ((target (getenv "HOST")))
    (cond ((string=? target "aarch64-w64-mingw32")
           (list gcc-toolchain-14
                 (make-llvm-mingw-toolchain "aarch64")))
          ((string-suffix? "-mingw32" target)
           (list gcc-toolchain-14
                 (make-mingw-pthreads-cross-toolchain target)))
          ((string-contains target "-linux-")
           (list gcc-toolchain-14
                 (list gcc-toolchain-14 "static")))
          ((string-contains target "darwin")
           (list clang-toolchain-19
                 libcxx ;; 19.1.7
                 lld-19))
          (else '())))))
