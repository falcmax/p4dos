/*
 * SSH server of the P4-DOS BIOS (wolfSSH): SFTP (what "scp" of OpenSSH 9+ uses, and
 * sftp, WinSCP, FileZilla) and legacy SCP uploads ("scp -O").
 *
 * The client sees the drives as /C (microSD) and /D (USB flash drive); "C:/..." works
 * too, and a path without a drive is on C:. Login: user "p4dos", password set in the
 * BIOS SETUP (Network page), "p4dos" until then. The host key is generated at the first
 * start and kept in NVS (bios/sshkey).
 */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

/* Start the server task on port 22 (call once; it waits for the network itself). */
void ssh_server_start(void);

/* Number of SSH sessions that have ended so far. */
unsigned ssh_server_sessions(void);

/* The login password (NVS bios/sshpass), "p4dos" if none was set. */
void ssh_server_get_password(char *out, unsigned size);
int ssh_server_set_password(const char *pw);   /* 0 or -1 */

#ifdef __cplusplus
}
#endif
