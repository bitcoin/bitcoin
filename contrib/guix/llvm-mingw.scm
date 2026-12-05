;; Copyright (c) 2026 The Bitcoin Core developers
;; Distributed under the MIT software license, see the accompanying
;; file COPYING or https://opensource.org/license/mit.

(define-module (llvm-mingw)
  #:use-module (guix build-system gnu)
  #:use-module (guix gexp)
  #:use-module (guix git-download)
  #:use-module (guix packages)
  #:use-module ((guix licenses) #:prefix license:)
  #:use-module ((gnu packages bash) #:select (bash-minimal))
  #:use-module ((gnu packages cmake) #:select (cmake-minimal))
  #:use-module ((gnu packages commencement) #:select (gcc-toolchain-14))
  #:use-module ((gnu packages llvm) #:select (clang-19 llvm-19 lld-19))
  #:use-module ((gnu packages ninja) #:select (ninja))
  #:use-module ((gnu packages python) #:select (python))
  #:use-module ((gnu packages version-control) #:select (git-minimal))
  #:export (make-llvm-mingw-toolchain))

(define mingw-w64-source
  (let ((commit "03d8a40f57649fbb773f1cdbe3a760f5e0943e76"))
    (origin
      (method git-fetch)
      (uri (git-reference
            (url "https://github.com/mingw-w64/mingw-w64")
            (commit commit)))
      (file-name (git-file-name "mingw-w64" commit))
      (sha256 (base32 "1z97h4cjhfv41pdq492pwmvi4q44w7ni32ckrlgxdqhl9kscsaf1")))))

(define (make-llvm-mingw-toolchain arch)
  (unless (member arch '("aarch64" "x86_64"))
    (error "Unsupported llvm-mingw target architecture" arch))
  (package
    (name (string-append "llvm-mingw-" arch))
    (version "20250114")
    (source
     (origin
       (method git-fetch)
       (uri (git-reference
             (url "https://github.com/mstorsjo/llvm-mingw")
             (commit "0087c59c17cbf02066abf71bed3300ce68babc19")))
       (file-name (git-file-name "llvm-mingw" version))
       (sha256 (base32 "1pp04gx8q05kyybr456c7l5385qb1p2cx6zkiy7zyij7nmwn49dq"))))
    (build-system gnu-build-system)
    (arguments
     (list
      #:strip-binaries? #f
      #:modules '((guix build gnu-build-system)
                  (guix build utils)
                  (ice-9 ftw))
      #:phases
      #~(modify-phases %standard-phases
          (add-after 'unpack 'prepare-runtime-sources
            (lambda* (#:key inputs #:allow-other-keys)
              (copy-recursively (assoc-ref inputs "mingw-w64-source") "mingw-w64")
              (for-each make-file-writable (find-files "mingw-w64"))
              (let ((llvm-source (assoc-ref inputs "llvm-source")))
                (mkdir "llvm-project")
                (for-each
                 (lambda (entry)
                   (let ((source (string-append llvm-source "/" entry))
                         (destination (string-append "llvm-project/" entry)))
                     (if (member entry '("compiler-rt" "runtimes"))
                         (begin
                           (copy-recursively source destination)
                           (for-each make-file-writable (find-files destination)))
                         (symlink source destination))))
                 (scandir llvm-source
                          (lambda (entry) (not (member entry '("." "..")))))))))
          (delete 'configure)
          (replace 'build
            (lambda _
              (let* ((target (string-append #$arch "-w64-windows-gnu"))
                     (resource-lib (string-append #$output "/lib/clang/19/lib"))
                     (target-lib (string-append resource-lib "/" target)))
                (setenv "CONFIG_SHELL" (which "sh"))
                (setenv "SHELL" (which "sh"))
                (setenv "CORES" (number->string (parallel-job-count)))
                (setenv "TOOLCHAIN_ARCHS" #$arch)
                (setenv "TOOLCHAIN_TARGET_OSES" "mingw32")

                (substitute* "install-wrappers.sh"
                  (("#!/bin/sh") (string-append "#!" (which "bash"))))
                (invoke "env" "CC=gcc" "./build-all.sh"
                        "--host-clang=clang" "--no-runtimes" #$output)
                (symlink (which "llvm-objdump")
                         (string-append #$output "/bin/llvm-objdump"))
                (symlink (which "clang-scan-deps")
                         (string-append #$output "/bin/clang-scan-deps"))

                (for-each unsetenv
                          '("CC" "CXX" "CPATH" "C_INCLUDE_PATH"
                            "CPLUS_INCLUDE_PATH" "LIBRARY_PATH"))
                (invoke "./build-mingw-w64.sh" "--with-default-msvcrt=ucrt" #$output)
                (invoke "./build-compiler-rt.sh" #$output)

                ;; Guix Clang searches for builtins under the target triple.
                (mkdir-p target-lib)
                (symlink (string-append "../windows/libclang_rt.builtins-" #$arch ".a")
                         (string-append target-lib "/libclang_rt.builtins.a"))

                (substitute* "build-libcxx.sh"
                  (("-DCMAKE_SYSTEM_NAME=Windows")
                   (string-append "-DCMAKE_C_COMPILER_TARGET=" target
                                  " -DLLVM_DEFAULT_TARGET_TRIPLE=" target
                                  " -DCMAKE_SYSTEM_NAME=Windows")))
                (invoke "env" "LDFLAGS=--unwindlib=none -nostdlib++"
                        "./build-libcxx.sh" "--disable-shared" #$output))))
          (replace 'check
            (lambda* (#:key tests? #:allow-other-keys)
              (when tests?
                (call-with-output-file "link-test.cpp"
                  (lambda (port)
                    (display "#include <stdexcept>\nint main() {\n"
                             port)
                    (display "  try { throw std::runtime_error(\"test\"); }\n"
                             port)
                    (display "  catch (const std::runtime_error&) { return 0; }\n}\n"
                             port)))
                (invoke (string-append #$output "/bin/" #$arch "-w64-mingw32-clang++")
                        "-static" "link-test.cpp" "-o" "link-test.exe")
                (invoke "bash" "-ec"
                        "llvm-readobj --file-headers link-test.exe | grep -F \"$1\""
                        "check-pe"
                        (if (string=? #$arch "aarch64")
                            "Machine: IMAGE_FILE_MACHINE_ARM64"
                            "Machine: IMAGE_FILE_MACHINE_AMD64")))))
          (delete 'install))))
    (native-inputs
     `(("mingw-w64-source" ,mingw-w64-source)
       ("llvm-source" ,(package-source llvm-19))
       ("cmake" ,cmake-minimal)
       ("gcc-toolchain" ,gcc-toolchain-14)
       ("git" ,git-minimal)
       ("ninja" ,ninja)
       ("python" ,python)))
    (inputs (list bash-minimal clang-19 llvm-19 lld-19))
    (home-page "https://github.com/mstorsjo/llvm-mingw")
    (synopsis "LLVM-based MinGW toolchain")
    (description "MinGW-w64 headers and UCRT libraries, compiler-rt builtins,
and static C++ runtimes for cross-compiling Windows executables with Clang.")
    (license (list license:isc license:asl2.0 license:zpl2.1
                   license:public-domain license:bsd-2 license:bsd-3
                   license:gpl3+ license:lgpl2.1+))))
