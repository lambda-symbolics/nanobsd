/*
 * A kernel module that evaluates the ACPI objects named in the module
 * property "names" (separated by commas) when it is loaded, and prints the
 * integer, string, buffer or package values.  Only objects without side
 * effects must be named: a method is run.  The module does nothing else and
 * can be unloaded at once.
 *
 * Usage: modload -s names='\PSPR,\_SB.PC00.PEG0._S0W' ./acpieval.kmod
 */
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/module.h>
#include <sys/systm.h>

#include <dev/acpi/acpireg.h>
#include <dev/acpi/acpivar.h>

MODULE(MODULE_CLASS_MISC, acpieval, NULL);

static void
acpieval_print(const char *name, const ACPI_OBJECT *obj, int depth)
{
	uint32_t i;

	switch (obj->Type) {
	case ACPI_TYPE_INTEGER:
		printf("acpieval: %*s%s = 0x%jx\n", depth * 2, "", name,
		    (uintmax_t)obj->Integer.Value);
		break;
	case ACPI_TYPE_STRING:
		printf("acpieval: %*s%s = \"%s\"\n", depth * 2, "", name,
		    obj->String.Pointer);
		break;
	case ACPI_TYPE_BUFFER:
		printf("acpieval: %*s%s = buffer of %u:", depth * 2, "", name,
		    obj->Buffer.Length);
		for (i = 0; i < obj->Buffer.Length && i < 32; i++)
			printf(" %02x", obj->Buffer.Pointer[i]);
		printf("\n");
		break;
	case ACPI_TYPE_PACKAGE:
		printf("acpieval: %*s%s = package of %u\n", depth * 2, "",
		    name, obj->Package.Count);
		if (depth < 3)
			for (i = 0; i < obj->Package.Count; i++)
				acpieval_print("-", &obj->Package.Elements[i],
				    depth + 1);
		break;
	case ACPI_TYPE_LOCAL_REFERENCE:
		printf("acpieval: %*s%s = reference\n", depth * 2, "", name);
		break;
	default:
		printf("acpieval: %*s%s: type %u\n", depth * 2, "", name,
		    obj->Type);
	}
}

static void
acpieval_one(const char *name)
{
	ACPI_BUFFER buf;
	ACPI_STATUS st;

	buf.Pointer = NULL;
	buf.Length = ACPI_ALLOCATE_BUFFER;
	st = AcpiEvaluateObject(NULL, __UNCONST(name), NULL, &buf);
	if (ACPI_FAILURE(st)) {
		printf("acpieval: %s: %s\n", name, AcpiFormatException(st));
		return;
	}
	if (buf.Pointer != NULL) {
		acpieval_print(name, buf.Pointer, 0);
		ACPI_FREE(buf.Pointer);
	} else
		printf("acpieval: %s: no value\n", name);
}

static int
acpieval_modcmd(modcmd_t cmd, void *arg)
{
	const char *names;
	char name[128];
	size_t i, n;

	switch (cmd) {
	case MODULE_CMD_INIT:
		if (arg == NULL || !prop_dictionary_get_string(arg, "names",
		    &names)) {
			printf("acpieval: no names given\n");
			return EINVAL;
		}
		for (i = 0;; names += i + 1) {
			for (i = 0; names[i] != '\0' && names[i] != ','; i++)
				continue;
			n = MIN(i, sizeof(name) - 1);
			memcpy(name, names, n);
			name[n] = '\0';
			if (n > 0)
				acpieval_one(name);
			if (names[i] == '\0')
				break;
		}
		return 0;
	case MODULE_CMD_FINI:
		return 0;
	default:
		return ENOTTY;
	}
}
