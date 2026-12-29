/*
 * A kernel module that prints, when it is loaded, the _BIX package of each
 * ACPI battery and the keyboard backlight status of the ThinkPad HKEY device
 * (MLCG).  Both methods only read state.  The module does nothing else and
 * can be unloaded at once.
 */
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/module.h>
#include <sys/systm.h>

#include <dev/acpi/acpireg.h>
#include <dev/acpi/acpivar.h>

MODULE(MODULE_CLASS_MISC, acpiprobe, NULL);

static void
acpiprobe_print_object(const char *what, const ACPI_OBJECT *obj)
{
	uint32_t i;

	if (obj->Type == ACPI_TYPE_INTEGER) {
		printf("acpiprobe: %s = 0x%jx\n", what,
		    (uintmax_t)obj->Integer.Value);
		return;
	}
	if (obj->Type != ACPI_TYPE_PACKAGE) {
		printf("acpiprobe: %s: object type %u\n", what, obj->Type);
		return;
	}
	for (i = 0; i < obj->Package.Count; i++) {
		const ACPI_OBJECT *e = &obj->Package.Elements[i];

		if (e->Type == ACPI_TYPE_INTEGER)
			printf("acpiprobe: %s[%u] = %ju\n", what, i,
			    (uintmax_t)e->Integer.Value);
		else if (e->Type == ACPI_TYPE_STRING)
			printf("acpiprobe: %s[%u] = \"%s\"\n", what, i,
			    e->String.Pointer);
		else
			printf("acpiprobe: %s[%u]: type %u\n", what, i,
			    e->Type);
	}
}

static ACPI_STATUS
acpiprobe_battery(ACPI_HANDLE hdl, UINT32 level, void *ctx, void **rv)
{
	ACPI_BUFFER buf;
	ACPI_STATUS st;

	st = acpi_eval_struct(hdl, "_BIX", &buf);
	if (ACPI_FAILURE(st)) {
		printf("acpiprobe: _BIX: %s\n", AcpiFormatException(st));
		return AE_OK;
	}
	acpiprobe_print_object("_BIX", buf.Pointer);
	ACPI_FREE(buf.Pointer);
	return AE_OK;
}

static ACPI_STATUS
acpiprobe_hkey(ACPI_HANDLE hdl, UINT32 level, void *ctx, void **rv)
{
	ACPI_OBJECT arg, ret;
	ACPI_OBJECT_LIST args;
	ACPI_BUFFER buf;
	ACPI_INTEGER val;
	ACPI_STATUS st;

	arg.Type = ACPI_TYPE_INTEGER;
	arg.Integer.Value = 0;
	args.Count = 1;
	args.Pointer = &arg;
	buf.Pointer = &ret;
	buf.Length = sizeof(ret);
	st = AcpiEvaluateObjectTyped(hdl, __UNCONST("MLCG"), &args, &buf,
	    ACPI_TYPE_INTEGER);
	if (ACPI_FAILURE(st)) {
		printf("acpiprobe: MLCG: %s\n", AcpiFormatException(st));
		return AE_OK;
	}
	val = ret.Integer.Value;
	printf("acpiprobe: MLCG(0) = 0x%jx (supported %d, level %ju)\n",
	    (uintmax_t)val, (val & 0x200) != 0, (uintmax_t)(val & 3));
	return AE_OK;
}

static int
acpiprobe_modcmd(modcmd_t cmd, void *arg)
{
	switch (cmd) {
	case MODULE_CMD_INIT:
		(void)AcpiGetDevices(__UNCONST("PNP0C0A"), acpiprobe_battery,
		    NULL, NULL);
		(void)AcpiGetDevices(__UNCONST("LEN0268"), acpiprobe_hkey,
		    NULL, NULL);
		return 0;
	case MODULE_CMD_FINI:
		return 0;
	default:
		return ENOTTY;
	}
}
