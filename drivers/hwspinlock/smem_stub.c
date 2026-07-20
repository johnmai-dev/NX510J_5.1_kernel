/* NX510J temporary stub so remote spinlock can link without full SMEM bring-up */
#include <linux/export.h>
#include <linux/types.h>

void *smem_find(unsigned id, unsigned size_in, unsigned to_proc, unsigned flags)
{
	return NULL;
}
EXPORT_SYMBOL(smem_find);
