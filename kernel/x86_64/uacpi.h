/*
 * uacpi.h: uACPI's headers, for aml.c and uacpi.c, before any of Torch's.
 * They bring the compiler's stddef.h and stdarg.h, whose macros u.h has
 * its own of.
 */
#include <uacpi/uacpi.h>
#include <uacpi/context.h>
#include <uacpi/event.h>
#include <uacpi/kernel_api.h>
#include <uacpi/namespace.h>
#include <uacpi/notify.h>
#include <uacpi/opregion.h>
#include <uacpi/resources.h>
#include <uacpi/sleep.h>
#include <uacpi/status.h>
#include <uacpi/utilities.h>

#undef va_start
#undef va_end
#undef va_arg
#undef offsetof
