/*
 * Jailhouse, a Linux-based partitioning hypervisor
 *
 * Root cell configuration for the WN board (i.MX8DXL B0 + LPDDR4, 2GB) —
 * SMRS multi-mode redundancy system.
 *
 * Derived from configs/arm64/imx8dxl.c (NXP, Alice Guo). The SoC-level fields
 * (GIC bases, LPUART console, CPU set, irqchips, vPCI layout) are taken over
 * unchanged; the memory map, MMIO exclusions and flags differ. See the comments at
 * each changed field for the reason.
 *
 * Topology:
 *   root cell   = A35 core0, owns everything except the reserved block
 *   inmate cell = A35 core1, Linux + a second SMRS node (see
 *                 imx8dxl-wn-inmate-linux.c)
 *   board-internal transport = ivshmem-v2 (SMRS raft) + ivshmem-net (UDP)
 *
 * This work is licensed under the terms of the GNU GPL, version 2.  See
 * the COPYING file in the top-level directory.
 */

#include <jailhouse/types.h>
#include <jailhouse/cell-config.h>

/*
 * WN board memory map (DDR = 0x8000_0000 .. 0x1_0000_0000, 2GB).
 *
 * The board device tree declares only 1GB (memory@80000000 reg = <0 0x80000000
 * 0 0x40000000>); u-boot rewrites that node at runtime from its own DRAM
 * detection, which is why the RAM-boot script can stage the initramfs at
 * 0xC000_0000. 2GB confirmed on hardware.
 *
 *   0x8000_0000 +0x5000_0000  root cell Linux (1.25GB, holes for dsp/vdev/cma
 *                             left inside — root is trusted, not sub-divided)
 *   vPCI MMCONFIG/BAR registers use 0x6F00_0000..0x6F1F_FFFF outside DDR.
 *   ---- everything below is ONE contiguous no-map reservation in the DT ----
 *   0xD000_0000 +0x2000_0000  inmate Linux RAM (512MB)
 *   0xFD90_0000 +0x0001_0000  ivshmem "demo" regions (5 sections, SMRS raft)
 *   0xFDA0_0000 +0x0010_0000  ivshmem-net regions (4 sections, veth)
 *   0xFDB0_0000 +0x0010_0000  inmate loader
 *   0xFDC0_0000 +0x0040_0000  hypervisor
 *   0xFE00_0000 ..            spare
 *
 * 512MB for the inmate, not the 256MB a "lean initramfs" suggests: the inmate
 * rootfs is an initramfs, so every file is unpacked into tmpfs and counts
 * against that budget. The measured image is ~128MB on disk / ~172MB as a cpio,
 * which leaves no headroom at 256MB. The root cell has 1.25GB either way, so the
 * extra 256MB costs nothing.
 *
 * The DT must reserve 0xD000_0000 + 0x3000_0000 as a SINGLE no-map block, not
 * piecewise. On RPi4 (2026-07-21) a piecewise reservation left the ~1.94MB
 * between the cell's root RAM end and the hypervisor unreserved; Linux used it
 * as ordinary RAM, eventually allocated from it, and the first write was
 * trapped by stage-2 -> CPU parked -> board lost. One block rules that out.
 */
#define WN_INMATE_RAM_BASE	0xd0000000
#define WN_INMATE_RAM_SIZE	0x20000000
#define WN_PCI_MMCFG_BASE	0x6f000000
#define WN_IVSHMEM_BASE		0xfd900000
#define WN_IVSHMEM_NET_BASE	0xfda00000
#define WN_LOADER_BASE		0xfdb00000
#define WN_HV_BASE		0xfdc00000

#define WN_ROOT_RAM_BASE	0x80000000
#define WN_ROOT_RAM_SIZE	(WN_INMATE_RAM_BASE - WN_ROOT_RAM_BASE)

struct {
	struct jailhouse_system header;
	__u64 cpus[1];
	struct jailhouse_memory mem_regions[16];
	struct jailhouse_irqchip irqchips[3];
	struct jailhouse_pci_device pci_devices[2];
} __attribute__((packed)) config = {
	.header = {
		.signature = JAILHOUSE_SYSTEM_SIGNATURE,
		.revision = JAILHOUSE_CONFIG_REVISION,
		.architecture = JAILHOUSE_ARM64,
		/*
		 * JAILHOUSE_SYS_HAS_PSCI is REQUIRED here and is the one
		 * functional difference from NXP's imx8dxl.c.
		 *
		 * This tree carries commit 365edd21 ("arm: skip SMCCC discovery
		 * on platforms without PSCI"), added for RPi4, which boots via
		 * spin-table with no EL3 firmware — there an SMC from EL2 is an
		 * unrecoverable synchronous abort. smccc_discover() therefore
		 * returns early unless this flag is set.
		 *
		 * i.MX8DXL does have proper ATF/PSCI (BL31 lives in imx-boot;
		 * `echo 0 > .../cpu1/online` yields "psci: CPU1 killed (polled
		 * 0 ms)" on this board), so the flag must be set or SMCCC
		 * discovery is silently skipped and the Spectre workarounds stay
		 * ARM_SMCCC_NOT_SUPPORTED forever.
		 */
		.flags = JAILHOUSE_SYS_VIRTUAL_DEBUG_CONSOLE |
			 JAILHOUSE_SYS_HAS_PSCI,
		.hypervisor_memory = {
			/* NXP: 0xbfc00000 (EVK map). Moved into the WN
			 * reserved block. */
			.phys_start = WN_HV_BASE,
			.size =       0x00400000,
		},
		.debug_console = {
			/* LPUART0 = ttyLP0, the AP debug console. Unchanged. */
			.address = 0x5a060000,
			.size = 0x1000,
			.flags = JAILHOUSE_CON_ACCESS_MMIO |
				 JAILHOUSE_CON_REGDIST_4,
			.type = JAILHOUSE_CON_TYPE_IMX_LPUART,
		},
		.platform_info = {
			/* Virtual registers outside RAM and the native PCIe window.
			 * The driver places BAR registers 1MB after MMCONFIG;
			 * neither may overlap reserved DDR or shared memory. */
			.pci_mmconfig_base = WN_PCI_MMCFG_BASE,
			.pci_mmconfig_end_bus = 0x0,
			.pci_is_virtual = 1,
			.pci_domain = 1, /* native i.MX PCIe owns domain 0 */
			.arm = {
				/* Unchanged: cross-checked against the WN dtb
				 * (compatible = "arm,gic-v3"). */
				.gic_version = 3,
				.gicd_base = 0x51a00000,
				.gicr_base = 0x51b00000,
				.maintenance_irq = 25,
			},
		},
		.root_cell = {
			.name = "imx8dxl-wn",
			.num_pci_devices = ARRAY_SIZE(config.pci_devices),
			.cpu_set_size = sizeof(config.cpus),
			.num_memory_regions = ARRAY_SIZE(config.mem_regions),
			.num_irqchips = ARRAY_SIZE(config.irqchips),
			/* SPI 2/3 -> INTID 34/35, both unused in the WN dtb. */
			.vpci_irq_base = 2, /* Not include 32 base */
		},
	},

	.cpus = {
		/* Both A35 cores; the inmate takes core1 at cell create time. */
		0x3,
	},

	.mem_regions = {
		/*
		 * ivshmem "demo" device 00:00.0 — carries the SMRS raft channel
		 * (/dev/uio0 via ivshmem_uio.ko). 3 peers, root is dev_id 0 and
		 * the inmate is dev_id 2, matching SMRS's
		 * IVSHMEM_DEV_ID(nid) = (nid & 1) ? 2 : 0  (raft/raft.h).
		 * Layout (state table, common RW, then one section per peer) is
		 * byte-for-byte the same shape as rpi4.c, which is what the
		 * 4-node SMRS deployment already runs on.
		 */
		{
			.phys_start = WN_IVSHMEM_BASE,
			.virt_start = WN_IVSHMEM_BASE,
			.size = 0x1000,
			.flags = JAILHOUSE_MEM_READ,
		},
		{
			.phys_start = WN_IVSHMEM_BASE + 0x1000,
			.virt_start = WN_IVSHMEM_BASE + 0x1000,
			.size = 0x9000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE,
		},
		{
			.phys_start = WN_IVSHMEM_BASE + 0xa000,
			.virt_start = WN_IVSHMEM_BASE + 0xa000,
			.size = 0x2000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE,
		},
		{
			.phys_start = WN_IVSHMEM_BASE + 0xc000,
			.virt_start = WN_IVSHMEM_BASE + 0xc000,
			.size = 0x2000,
			.flags = JAILHOUSE_MEM_READ,
		},
		{
			.phys_start = WN_IVSHMEM_BASE + 0xe000,
			.virt_start = WN_IVSHMEM_BASE + 0xe000,
			.size = 0x2000,
			.flags = JAILHOUSE_MEM_READ,
		},
		/*
		 * ivshmem-net device 00:01.0 — virtual ethernet between the two
		 * cells, used to bridge board-internal traffic onto the real
		 * NIC so cross-board UDP works from the inmate too.
		 * The macro expands to exactly 4 regions spanning 1MB.
		 */
		JAILHOUSE_SHMEM_NET_REGIONS(WN_IVSHMEM_NET_BASE, 0),
		/*
		 * MMIO below DDR, excluding the GIC windows from imx8dxl.dtsi:
		 * GICD: 0x51a00000 + 0x10000, GICR: 0x51b00000 + 0xc0000.
		 * These accesses must trap to Jailhouse's interrupt emulation.
		 * A direct mapping bypasses the registered MMIO handlers.
		 */
		{
			.phys_start = 0x00000000,
			.virt_start = 0x00000000,
			.size =	      0x51a00000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE |
				JAILHOUSE_MEM_IO,
		},
		{
			.phys_start = 0x51a10000,
			.virt_start = 0x51a10000,
			.size =	      0x000f0000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE |
				JAILHOUSE_MEM_IO,
		},
		{
			.phys_start = 0x51bc0000,
			.virt_start = 0x51bc0000,
			.size =	      0x1d440000, /* stop before virtual PCI */
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE |
				JAILHOUSE_MEM_IO,
		},
		/* Leave both ECAM and BAR registers unmapped for MMIO traps. */
		{
			.phys_start = 0x6f200000,
			.virt_start = 0x6f200000,
			.size =	      0x10e00000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE |
				JAILHOUSE_MEM_IO,
		},
		/*
		 * Root cell RAM. NXP had 0x80200000 + 0x21d00000, which ends at
		 * 0xa1f00000 and therefore overlapped its own "Inmate memory"
		 * region at 0xa1700000 by 8MB — fixed here by construction:
		 * root RAM stops exactly where the reserved block begins.
		 */
		{
			.phys_start = WN_ROOT_RAM_BASE,
			.virt_start = WN_ROOT_RAM_BASE,
			.size = WN_ROOT_RAM_SIZE,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE |
				JAILHOUSE_MEM_EXECUTE,
		},
		/* Inmate memory — root needs it mapped R/W to stage the inmate
		 * kernel/dtb/initrd via `jailhouse cell load`. */
		{
			.phys_start = WN_INMATE_RAM_BASE,
			.virt_start = WN_INMATE_RAM_BASE,
			.size = WN_INMATE_RAM_SIZE,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE,
		},
		/* Loader */
		{
			.phys_start = WN_LOADER_BASE,
			.virt_start = WN_LOADER_BASE,
			.size = 0x100000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE |
				JAILHOUSE_MEM_EXECUTE,
		},
	},

	.irqchips = {
		/* GIC — root starts out owning every SPI; the ones the inmate
		 * declares are handed over at cell create time. Unchanged. */
		{
			.address = 0x51a00000,
			.pin_base = 32,
			.pin_bitmap = {
				0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff,
			},
		},
		{
			.address = 0x51a00000,
			.pin_base = 160,
			.pin_bitmap = {
				0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff,
			},
		},
		{
			.address = 0x51a00000,
			.pin_base = 288,
			.pin_bitmap = {
				0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff,
			},
		},
	},

	.pci_devices = {
		{ /* IVSHMEM 0001:00:00.0 (SMRS raft channel) */
			.type = JAILHOUSE_PCI_TYPE_IVSHMEM,
			.domain = 1,
			.bdf = 0 << 3,
			.bar_mask = JAILHOUSE_IVSHMEM_BAR_MASK_INTX,
			.shmem_regions_start = 0,
			.shmem_dev_id = 0,
			.shmem_peers = 3,
			.shmem_protocol = JAILHOUSE_SHMEM_PROTO_UNDEFINED,
		},
		{ /* IVSHMEM 0001:00:01.0 (networking) */
			.type = JAILHOUSE_PCI_TYPE_IVSHMEM,
			.domain = 1,
			.bdf = 1 << 3,
			.bar_mask = JAILHOUSE_IVSHMEM_BAR_MASK_INTX,
			.shmem_regions_start = 5,
			.shmem_dev_id = 0,
			.shmem_peers = 2,
			.shmem_protocol = JAILHOUSE_SHMEM_PROTO_VETH,
		},
	},
};
