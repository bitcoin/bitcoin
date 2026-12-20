@echo off
setlocal enabledelayedexpansion
REM Windows CI driver for libsecp521r1 (MSVC cl.exe and clang-cl, x64 and x86).
REM Usage: p521\ci\ci_win.bat [<x64|x86> <cl|clang-cl> [extra_cflags...]]

set "P521_DIR=%~dp0.."
set ARCH=%1
set COMP=%2
if "%ARCH%"=="" set ARCH=x64
if "%COMP%"=="" set COMP=cl
if not "%1"=="" shift /1
if not "%1"=="" shift /1
set EXTRA_FLAGS=
:flagloop
if "%1"=="" goto flagsdone
set EXTRA_FLAGS=!EXTRA_FLAGS! %1
shift /1
goto flagloop
:flagsdone

call "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvarsall.bat" %ARCH% || exit /b 1

if /I "%COMP%"=="clang-cl" (
    set "PATH=C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Tools\Llvm\x64\bin;%PATH%"
    set CC=clang-cl.exe
    set WARN=/W3 /WX /D_CRT_SECURE_NO_WARNINGS -Wno-unused-function
    if /I "%ARCH%"=="x86" set WARN=!WARN! -m32
) else (
    set CC=cl.exe
    set WARN=/W3 /WX /D_CRT_SECURE_NO_WARNINGS /wd4146 /wd4244 /wd4267
)

set MODS=/DECMULT_WINDOW_SIZE=13 /DENABLE_MODULE_ECDH /DENABLE_MODULE_RECOVERY /DENABLE_MODULE_EXTRAKEYS /DENABLE_MODULE_HD /DENABLE_MODULE_SCHNORRSIG /DENABLE_MODULE_MUSIG /DENABLE_MODULE_SILENTPAYMENTS /DENABLE_MODULE_ELLSQ
set INC=/Iinclude /Isrc /I..\src
set B=build-ci-win

cd /d "%P521_DIR%" || exit /b 1
if exist %B% rmdir /s /q %B%
mkdir %B% || exit /b 1

REM 1. Build static library libsecp521r1.lib and verify public-header co-inclusion link test.
%CC% /nologo /O2 %WARN% %EXTRA_FLAGS% %MODS% %INC% /c src\secp521r1.c /Fo%B%\secp521r1.obj || goto fail
%CC% /nologo /O2 %WARN% %EXTRA_FLAGS% %MODS% %INC% /c src\precomputed_ecmult.c /Fo%B%\precomputed_ecmult.obj || goto fail
%CC% /nologo /O2 %WARN% %EXTRA_FLAGS% %MODS% %INC% /c src\precomputed_ecmult_gen.c /Fo%B%\precomputed_ecmult_gen.obj || goto fail
lib.exe /nologo /OUT:%B%\libsecp521r1.lib %B%\secp521r1.obj %B%\precomputed_ecmult.obj %B%\precomputed_ecmult_gen.obj || goto fail

%CC% /nologo /O2 %WARN% %EXTRA_FLAGS% %MODS% /DSECP521R1_STATIC /Iinclude /I..\include src\test_link.c %B%\libsecp521r1.lib /Fe%B%\test_link.exe /Fo%B%\ || goto fail

REM 2. Build core, API/vector verification, exhaustive, and small-order exhaustive tests (normal + VERIFY).
%CC% /nologo /O2 %WARN% %EXTRA_FLAGS% %INC% src\tests.c /Fe%B%\test_core.exe /Fo%B%\ || goto fail
%CC% /nologo /O2 %WARN% %EXTRA_FLAGS% /DVERIFY %INC% src\tests.c /Fe%B%\test_core_v.exe /Fo%B%\ || goto fail

%CC% /nologo /O2 %WARN% %EXTRA_FLAGS% %MODS% /DSECP521R1_STATIC %INC% src\test_verify.c %B%\libsecp521r1.lib /Fe%B%\test_verify.exe /Fo%B%\ || goto fail
%CC% /nologo /O2 %WARN% %EXTRA_FLAGS% /DVERIFY %MODS% /DSECP521R1_STATIC %INC% src\test_verify.c src\secp521r1.c %B%\precomputed_ecmult.obj %B%\precomputed_ecmult_gen.obj /Fe%B%\test_verify_v.exe /Fo%B%\ || goto fail

%CC% /nologo /O2 %WARN% %EXTRA_FLAGS% %MODS% %INC% src\tests_exhaustive.c %B%\precomputed_ecmult.obj %B%\precomputed_ecmult_gen.obj /Fe%B%\test_exhaustive.exe /Fo%B%\ || goto fail
%CC% /nologo /O2 %WARN% %EXTRA_FLAGS% /DVERIFY %MODS% %INC% src\tests_exhaustive.c %B%\precomputed_ecmult.obj %B%\precomputed_ecmult_gen.obj /Fe%B%\test_exhaustive_v.exe /Fo%B%\ || goto fail

%CC% /nologo /O2 %WARN% %EXTRA_FLAGS% %MODS% %INC% /DEXHAUSTIVE_TEST_ORDER=7 src\tests_exhaustive.c src\precomputed_ecmult.c src\precomputed_ecmult_gen.c /Fe%B%\test_ex_ord_7.exe /Fo%B%\ || goto fail
%CC% /nologo /O2 %WARN% %EXTRA_FLAGS% /DVERIFY %MODS% %INC% /DEXHAUSTIVE_TEST_ORDER=7 src\tests_exhaustive.c src\precomputed_ecmult.c src\precomputed_ecmult_gen.c /Fe%B%\test_ex_ord_7_v.exe /Fo%B%\ || goto fail

REM 3. Run all compiled Windows test binaries.
%B%\test_link.exe || goto fail
%B%\test_core.exe 32 || goto fail
%B%\test_core_v.exe 16 || goto fail
%B%\test_verify.exe || goto fail
%B%\test_verify_v.exe || goto fail
%B%\test_exhaustive.exe || goto fail
%B%\test_exhaustive_v.exe || goto fail
%B%\test_ex_ord_7.exe || goto fail
%B%\test_ex_ord_7_v.exe || goto fail

REM 4. When no widemul override was specified on x64, also exercise portable 32-bit field_21x25.
if "%EXTRA_FLAGS%"=="" (
    %CC% /nologo /O2 %WARN% /DUSE_FORCE_WIDEMUL_INT64 /DVERIFY %INC% src\tests.c /Fe%B%\test_core32.exe /Fo%B%\ || goto fail
    %B%\test_core32.exe 16 || goto fail
)

rmdir /s /q %B%
echo p521\ci\ci_win.bat: all checks passed
exit /b 0

:fail
if exist %B% rmdir /s /q %B%
exit /b 1
