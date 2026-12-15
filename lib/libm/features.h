/*
 * features.h: what musl's math (third_party/musl, design.md D17) wants of
 * musl's own features.h, for building it as Torch's libm.
 */
#define hidden	__attribute__((__visibility__("hidden")))
#define weak_alias(old, new) \
	extern __typeof(old) new __attribute__((__weak__, __alias__(#old)))
