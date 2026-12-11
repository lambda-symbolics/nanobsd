/* Trace one short suspend on #232. acpi_enter_freeze reads LPIT twice. */
#pragma D option quiet
BEGIN { holding = 0; edges = 0; }
fbt::acpi_enter_freeze:entry { self->freeze = 1; }
fbt::acpi_slp_s0_read:entry /self->freeze/ {
	edges++;
	holding = edges == 1;
	@bound[holding] = count();
}
sdt:kernel:callout:entry /holding/ { @callout[sym(arg1)] = count(); }
sdt:kernel:intr:entry /holding/ { @irq[sym(arg0)] = count(); }
fbt::lapic_oneshot:entry /holding/ { @oneshot[cpu,arg0] = count(); }
fbt::mi_switch:entry /holding/ { @switches[execname] = count(); }
END {
	printa("edge %d %@d\n", @bound);
	printa("call %a %@d\n", @callout);
	printa("irq  %a %@d\n", @irq);
	printa("oneshot cpu%d ticks%d %@d\n", @oneshot);
	printa("switch %s %@d\n", @switches);
}
