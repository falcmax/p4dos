/*
 * wolfCrypt + wolfSSH configuration for the P4-DOS BIOS SSH server (from MiniMAME-P4)
 * (SCP and SFTP uploads to the SD card). wolfCrypt only, no TLS.
 * Sources: wolfSSL 5.8.2 and wolfSSH 1.4.20 (GPLv3), see VERSIONS.
 */
#ifndef MINIMAME_WOLF_USER_SETTINGS_H
#define MINIMAME_WOLF_USER_SETTINGS_H

/* ---- platform */
#define WOLFCRYPT_ONLY
#define SINGLE_THREADED             /* one SSH session at a time, in one task */
#define NO_DEV_RANDOM
#define NO_WRITEV
#define NO_WOLFSSL_DIR
#define WOLFSSL_NO_CURRDIR
#define SIZEOF_LONG_LONG 8
#define WOLFSSL_SMALL_STACK         /* big temporaries on the heap (PSRAM) */
#define NO_ASN_TIME                 /* no certificate dates to check */
#define WOLFSSL_IGNORE_FILE_WARN

/* entropy from the ESP32-P4 hardware RNG (p4_rand_block in ssh_server.c) */
extern int p4_rand_block(unsigned char *output, unsigned int sz);
#define CUSTOM_RAND_GENERATE_SEED p4_rand_block   /* seeds the Hash DRBG */

/* ---- math */
#define WOLFSSL_SP_MATH_ALL
#define SP_INT_BITS 4096
#define WOLFSSL_PUBLIC_MP
#define ECC_TIMING_RESISTANT
#define TFM_TIMING_RESISTANT
#define WC_RSA_BLINDING

/* ---- algorithms used by SSH */
#define HAVE_ECC
#define HAVE_CURVE25519
#define HAVE_ED25519
#define WOLFSSL_SHA384
#define WOLFSSL_SHA512
#define HAVE_AESGCM
#define GCM_TABLE_4BIT              /* 512-byte GHASH table: much faster than the 64-bit multiply on RV32 */
#define WC_NO_CACHE_RESISTANT       /* RISC-V default AES_TOUCH_LINES reads every table line per lookup: ~30x slower */
#define WOLFSSL_AES_COUNTER
#define WOLFSSL_AES_DIRECT
#define WOLFSSL_KEY_GEN             /* host key generated on the board */
#define HAVE_CHACHA
#define HAVE_POLY1305

#define NO_DSA
#define NO_RC4
#define NO_MD4
#define NO_PSK
#define NO_DES3
#define NO_OLD_TLS

/* ---- wolfSSH */
#define WOLFSSL_WOLFSSH             /* SSH KDF in wolfCrypt */
#define WOLFSSH_SFTP                /* what OpenSSH 9+ "scp" uses by default */
#define WOLFSSH_SCP                 /* legacy "scp -O" */
#define WOLFSSH_SCP_USER_CALLBACKS  /* SCP file handling in ssh_server.c */
#define NO_WOLFSSH_CLIENT
#define WOLFSSH_NO_TIMESTAMP
#define DEFAULT_WINDOW_SZ   (256 * 1024)   /* channel buffer lives in PSRAM */
#define WOLFSSH_MAX_SFTP_RW (32 * 1024)
/* port.h only defines these for its own SCP callbacks, SFTP needs them too */
#define WMKDIR(fs,p,m) mkdir((p),(m))
#define WCHDIR(fs,p)   (-1)        /* no current directory in ESP-IDF */

/* P4-DOS patches in wolfssh/src (SETSTAT size -> truncate) */
#define WOLFSSH_P4DOS
#include <unistd.h>

#endif
