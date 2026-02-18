#include <linux/module.h>
#include <linux/export-internal.h>
#include <linux/compiler.h>

MODULE_INFO(name, KBUILD_MODNAME);

__visible struct module __this_module
__section(".gnu.linkonce.this_module") = {
	.name = KBUILD_MODNAME,
	.init = init_module,
#ifdef CONFIG_MODULE_UNLOAD
	.exit = cleanup_module,
#endif
	.arch = MODULE_ARCH_INIT,
};



static const struct modversion_info ____versions[]
__used __section("__versions") = {
	{ 0x85e787b5, "setattr_prepare" },
	{ 0xa5d2285c, "iget_locked" },
	{ 0xd36b6cbe, "clear_nlink" },
	{ 0xa61fd7aa, "__check_object_size" },
	{ 0x5657e2ef, "d_instantiate" },
	{ 0xd36b6cbe, "clear_inode" },
	{ 0x092a35a2, "_copy_from_user" },
	{ 0xb03fd70b, "unregister_filesystem" },
	{ 0x1dd0ae19, "mark_buffer_dirty" },
	{ 0x692d8520, "d_make_root" },
	{ 0x5a844b26, "__x86_indirect_thunk_r15" },
	{ 0x39222a6d, "sb_set_blocksize" },
	{ 0xf8491da5, "d_splice_alias" },
	{ 0xa53f4e29, "memcpy" },
	{ 0xcb8b6ec6, "kfree" },
	{ 0xb03fd70b, "register_filesystem" },
	{ 0xd272d446, "__fentry__" },
	{ 0x1c434a31, "simple_inode_init_ts" },
	{ 0x5a844b26, "__x86_indirect_thunk_rax" },
	{ 0x9174f503, "kill_block_super" },
	{ 0xd36b6cbe, "unlock_new_inode" },
	{ 0xe8213e80, "_printk" },
	{ 0x2a80871a, "make_kuid" },
	{ 0x391577a4, "truncate_inode_pages_final" },
	{ 0xd710adbf, "__kmalloc_large_noprof" },
	{ 0x9479a1e8, "strnlen" },
	{ 0x4d40f3a6, "const_pcpu_hot" },
	{ 0x90a48d82, "__ubsan_handle_out_of_bounds" },
	{ 0x1dd0ae19, "__brelse" },
	{ 0x4ae4768b, "sync_dirty_buffer" },
	{ 0xbd03ed67, "random_kmalloc_seed" },
	{ 0x77ae4fd6, "setattr_copy" },
	{ 0x2e24a63e, "set_nlink" },
	{ 0xf46d5bf3, "mutex_lock" },
	{ 0x2435d559, "strncmp" },
	{ 0xefc0bd20, "from_kgid" },
	{ 0xc609ff70, "strncpy" },
	{ 0xc1e6c71e, "__mutex_init" },
	{ 0x885eccdf, "__bread_gfp" },
	{ 0xe54e0a6b, "__fortify_panic" },
	{ 0x81d6dd8f, "default_llseek" },
	{ 0x7883379a, "from_kuid" },
	{ 0x5a844b26, "__x86_indirect_thunk_r10" },
	{ 0xd272d446, "__x86_return_thunk" },
	{ 0x092a35a2, "_copy_to_user" },
	{ 0x1f291fe7, "make_kgid" },
	{ 0x7a6661ca, "ktime_get_real_seconds" },
	{ 0x82fd7238, "__ubsan_handle_shift_out_of_bounds" },
	{ 0x4664303d, "generic_read_dir" },
	{ 0xf46d5bf3, "mutex_unlock" },
	{ 0x93247f89, "init_user_ns" },
	{ 0xd36b6cbe, "inc_nlink" },
	{ 0x70db3fe4, "__kmalloc_cache_noprof" },
	{ 0x342b22f8, "get_tree_bdev" },
	{ 0xebc4978b, "d_parent_ino" },
	{ 0xd36b6cbe, "drop_nlink" },
	{ 0xfed1e3bc, "kmalloc_caches" },
	{ 0xd5fe4aff, "iget_failed" },
	{ 0xba157484, "module_layout" },
};

static const u32 ____version_ext_crcs[]
__used __section("__version_ext_crcs") = {
	0x85e787b5,
	0xa5d2285c,
	0xd36b6cbe,
	0xa61fd7aa,
	0x5657e2ef,
	0xd36b6cbe,
	0x092a35a2,
	0xb03fd70b,
	0x1dd0ae19,
	0x692d8520,
	0x5a844b26,
	0x39222a6d,
	0xf8491da5,
	0xa53f4e29,
	0xcb8b6ec6,
	0xb03fd70b,
	0xd272d446,
	0x1c434a31,
	0x5a844b26,
	0x9174f503,
	0xd36b6cbe,
	0xe8213e80,
	0x2a80871a,
	0x391577a4,
	0xd710adbf,
	0x9479a1e8,
	0x4d40f3a6,
	0x90a48d82,
	0x1dd0ae19,
	0x4ae4768b,
	0xbd03ed67,
	0x77ae4fd6,
	0x2e24a63e,
	0xf46d5bf3,
	0x2435d559,
	0xefc0bd20,
	0xc609ff70,
	0xc1e6c71e,
	0x885eccdf,
	0xe54e0a6b,
	0x81d6dd8f,
	0x7883379a,
	0x5a844b26,
	0xd272d446,
	0x092a35a2,
	0x1f291fe7,
	0x7a6661ca,
	0x82fd7238,
	0x4664303d,
	0xf46d5bf3,
	0x93247f89,
	0xd36b6cbe,
	0x70db3fe4,
	0x342b22f8,
	0xebc4978b,
	0xd36b6cbe,
	0xfed1e3bc,
	0xd5fe4aff,
	0xba157484,
};
static const char ____version_ext_names[]
__used __section("__version_ext_names") =
	"setattr_prepare\0"
	"iget_locked\0"
	"clear_nlink\0"
	"__check_object_size\0"
	"d_instantiate\0"
	"clear_inode\0"
	"_copy_from_user\0"
	"unregister_filesystem\0"
	"mark_buffer_dirty\0"
	"d_make_root\0"
	"__x86_indirect_thunk_r15\0"
	"sb_set_blocksize\0"
	"d_splice_alias\0"
	"memcpy\0"
	"kfree\0"
	"register_filesystem\0"
	"__fentry__\0"
	"simple_inode_init_ts\0"
	"__x86_indirect_thunk_rax\0"
	"kill_block_super\0"
	"unlock_new_inode\0"
	"_printk\0"
	"make_kuid\0"
	"truncate_inode_pages_final\0"
	"__kmalloc_large_noprof\0"
	"strnlen\0"
	"const_pcpu_hot\0"
	"__ubsan_handle_out_of_bounds\0"
	"__brelse\0"
	"sync_dirty_buffer\0"
	"random_kmalloc_seed\0"
	"setattr_copy\0"
	"set_nlink\0"
	"mutex_lock\0"
	"strncmp\0"
	"from_kgid\0"
	"strncpy\0"
	"__mutex_init\0"
	"__bread_gfp\0"
	"__fortify_panic\0"
	"default_llseek\0"
	"from_kuid\0"
	"__x86_indirect_thunk_r10\0"
	"__x86_return_thunk\0"
	"_copy_to_user\0"
	"make_kgid\0"
	"ktime_get_real_seconds\0"
	"__ubsan_handle_shift_out_of_bounds\0"
	"generic_read_dir\0"
	"mutex_unlock\0"
	"init_user_ns\0"
	"inc_nlink\0"
	"__kmalloc_cache_noprof\0"
	"get_tree_bdev\0"
	"d_parent_ino\0"
	"drop_nlink\0"
	"kmalloc_caches\0"
	"iget_failed\0"
	"module_layout\0"
;

MODULE_INFO(depends, "");


MODULE_INFO(srcversion, "66B2BE676D5CA42D9C05445");
