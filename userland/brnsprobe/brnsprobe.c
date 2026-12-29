/*
 * A kernel module that evaluates the ThinkPad firmware method
 * \_SB.PC00.LPCB.EC.BRNS when it is loaded.  BRNS sends the brightness level
 * stored by the firmware to the graphics driver as an opregion request.  The
 * firmware runs the same method at each AC adapter change, so the module
 * reproduces the backlight request of a charger plug.  The module does
 * nothing else and can be unloaded at once.
 */
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/module.h>
#include <sys/systm.h>

#include <dev/acpi/acpireg.h>
#include <dev/acpi/acpivar.h>

MODULE(MODULE_CLASS_MISC, brnsprobe, NULL);

static int
brnsprobe_modcmd(modcmd_t cmd, void *arg)
{
	ACPI_HANDLE hdl;
	ACPI_STATUS st;

	switch (cmd) {
	case MODULE_CMD_INIT:
		st = AcpiGetHandle(NULL, __UNCONST("\\_SB.PC00.LPCB.EC.BRNS"),
		    &hdl);
		if (ACPI_FAILURE(st)) {
			printf("brnsprobe: BRNS not found: %s\n",
			    AcpiFormatException(st));
			return ENOENT;
		}
		st = AcpiEvaluateObject(hdl, NULL, NULL, NULL);
		printf("brnsprobe: BRNS evaluated: %s\n",
		    AcpiFormatException(st));
		return 0;
	case MODULE_CMD_FINI:
		return 0;
	default:
		return ENOTTY;
	}
}
