# SSH server (SFTP / SCP) for copying romsets to the SD card.
# wolfCrypt (from wolfSSL) + wolfSSH, configured in include/user_settings.h.
set(WC wolfssl/wolfcrypt/src)
set(WOLFCRYPT_SRCS
    ${WC}/aes.c ${WC}/asn.c ${WC}/coding.c ${WC}/curve25519.c
    ${WC}/fe_operations.c ${WC}/ge_operations.c ${WC}/ed25519.c ${WC}/dh.c
    ${WC}/ecc.c ${WC}/error.c ${WC}/hash.c ${WC}/hmac.c ${WC}/kdf.c
    ${WC}/logging.c ${WC}/memory.c ${WC}/random.c ${WC}/rsa.c ${WC}/sha.c
    ${WC}/sha256.c ${WC}/sha512.c ${WC}/sha3.c ${WC}/sp_int.c ${WC}/wolfmath.c
    ${WC}/wc_port.c ${WC}/wc_encrypt.c ${WC}/signature.c ${WC}/pwdbased.c
    ${WC}/chacha.c ${WC}/poly1305.c ${WC}/chacha20_poly1305.c ${WC}/cpuid.c
    ${WC}/md5.c)
set(WS wolfssh/src)
set(WOLFSSH_SRCS
    ${WS}/internal.c ${WS}/io.c ${WS}/keygen.c ${WS}/log.c ${WS}/port.c
    ${WS}/ssh.c ${WS}/wolfscp.c ${WS}/wolfsftp.c)

idf_component_register(
    SRCS "ssh_server.c" ${WOLFCRYPT_SRCS} ${WOLFSSH_SRCS}
    INCLUDE_DIRS "include" "wolfssl" "wolfssh"
    REQUIRES lwip esp_hw_support nvs_flash)

target_compile_definitions(${COMPONENT_LIB} PUBLIC WOLFSSL_USER_SETTINGS WOLFSSH_USER_SETTINGS)
target_compile_options(${COMPONENT_LIB} PRIVATE -w -Wno-error)
