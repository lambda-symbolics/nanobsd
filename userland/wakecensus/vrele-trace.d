/* Use a short timed hold. Count the callers that set sub-four-tick timers. */
#pragma D option quiet
BEGIN { e = 0; go = 0; }
fbt::acpi_enter_freeze:entry { self->f = 1; }
fbt::acpi_slp_s0_read:entry /self->f/ {
	e++;
	go = e == 1;
	@edge[go] = count();
}
sdt:kernel:callout:schedule /go && arg4 <= 3/ {
	@short[cpu,sym(arg1),arg4,execname,stack(8)] = count();
}
sdt:kernel:callout:entry /go/ { @calls[cpu,sym(arg1)] = count(); }
fbt::callout_next_ticks:return /go && arg1 < 4/ { @deadline[cpu,arg1] = count(); }
END {
	printa("edge %d %@d\n", @edge);
	printa("deadline cpu%d ticks%d %@d\n", @deadline);
	printa("call cpu%d %a %@d\n", @calls);
	printa("short cpu%d %a ticks%d proc %s %k %@d\n", @short);
}