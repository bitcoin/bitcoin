;; Copyright (c) The Bitcoin Core developers
;; Distributed under the MIT software license, see the accompanying
;; file COPYING or https://opensource.org/license/mit.

(use-modules ((gnu packages bash) #:select (bash-minimal))
             ((gnu packages cmake) #:select (cmake-minimal-4))
             ((gnu packages commencement) #:select (gcc-toolchain-14))
             ((gnu packages compression) #:select (gzip))
             ((gnu packages llvm) #:select (clang-toolchain-22 libcxx lld-22))
             ((gnu packages version-control) #:select (git-minimal))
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
        cmake-minimal-4
        gnu-make
        ;; Git
        git-minimal)
  (let ((target (getenv "HOST")))
    (cond ((string-suffix? "-mingw32" target)
           (list gcc-toolchain-14
                 (make-mingw-pthreads-cross-toolchain target)))
          ((string-contains target "-linux-")
           (list gcc-toolchain-14
                 (list gcc-toolchain-14 "static")))
          ((string-contains target "darwin")
           (list clang-toolchain-22
                 libcxx ;; 22.1.8
                 lld-22))
          (else '())))))
