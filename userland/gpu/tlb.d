fbt::intel_gt_invalidate_tlbs:entry { self->t = timestamp; @calls = count(); }
fbt::intel_gt_invalidate_tlbs:return /self->t/ { @us = quantize((timestamp - self->t) / 1000); self->t = 0; }
