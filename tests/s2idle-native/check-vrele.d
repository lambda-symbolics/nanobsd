/* Use in a disposable guest with the queue_release module option. */
#pragma D option quiet
BEGIN { stage = 0; target = 0; retries = 0; held = 0; released = 0; }
fbt::vfs_suspend_all:return /arg1 == 0/ { stage = 1; owner = tid; }
fbt::vrele_async:entry /stage == 1 && tid == owner/ { target = arg0; }
fbt::kpause:entry /stage == 1 && stringof(arg0) == "vrele"/ { retries++; }
fbt::vfs_resume_all:entry /stage == 1 && tid == owner/ { stage = 2; }
fbt::vrele_deferred:entry /target && arg0 == target && stage == 1/ { held++; }
fbt::vrele_deferred:entry /target && arg0 == target && stage == 2/ { released++; }
END {
	printf("stage=%d queued=%d retries=%d processed_during_hold=%d released=%d\n",
	    stage, target != 0, retries, held, released);
}