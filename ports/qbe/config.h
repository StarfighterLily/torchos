/*
 * config.h: what QBE's Makefile writes for the machine it's built on, the
 * target its output is for unless -t says another. Torch's ABI is System V's
 * on x86-64 and AAPCS64 on AArch64, so QBE's Linux targets are Torch's.
 */
#ifdef __aarch64__
#define Deftgt T_arm64
#else
#define Deftgt T_amd64_sysv
#endif
