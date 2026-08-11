/*
 * Jailhouse, a Linux-based partitioning hypervisor
 *
 * Linux inmate cell for the WN board (i.MX8DXL B0) — SMRS node on A35 core1.
 *
 * A35 core1, 512MB RAM, no direct hardware except the shared debug UART.
 * (512 and not 256: the rootfs is an initramfs, so it is unpacked into tmpfs and
 * the ~172MB cpio would leave no headroom. See imx8dxl-wn.c for the full map.)
 * Runs a lean Linux (imx-image-wn-inmate initramfs) plus raft_node, and talks
 * to the root cell's SMRS node over ivshmem-v2. Cross-board UDP is reached via
 * the ivshmem-net veth, which the root cell bridges onto the real NIC.
 *
 * This is the wn-board counterpart of configs/arm64/rpi4-linux-demo.c, which is
 * the configuration the existing 4-node SMRS deployment runs on; the structure
 * is deliberately kept identical so that SMRS needs no protocol change. The
 * SoC-specific fields (GIC base, LPUART console, IRQ numbers) come from
 * imx8dxl.c / imx8dxl-inmate-demo.c.
 *
 * Together with the root cell this gives two genuinely independent fault
 * domains on one board: destroying this cell must leave the root Linux
 * untouched. That property is the whole point — a single Linux across both A35
 * cores cannot provide it, because one kernel oops takes down both SMRS nodes.
 *
 * This work is licensed under the terms of the GNU GPL, version 2.  See
 * the COPYING file in the top-level directory.
 */

#include <jailhouse/types.h>
#include <jailhouse/cell-config.h>

/* Keep in sync with imx8dxl-wn.c */
#define WN_INMATE_RAM_BASE	0xd0000000
#define WN_INMATE_RAM_SIZE	0x20000000
#define WN_IVSHMEM_BASE		0xfd900000
#define WN_IVSHMEM_NET_BASE	0xfda00000

/*
 * The loader (inmates/tools/arm64/linux-loader.bin) is mapped at virt 0 and
 * aliases the first 64KB of the inmate's physical RAM. The main RAM region must
 * therefore start AFTER that alias, otherwise the two regions overlap and
 * `jailhouse cell load` corrupts the loader. This is exactly the bug fixed for
 * RPi4 in 24da0185 ("configs: rpi4: fix inmate RAM start to skip loader alias
 * region"); do not "simplify" it back into one region.
 */
#define WN_INMATE_LOADER_SIZE	0x10000

struct {
	struct jailhouse_cell_desc cell;
	__u64 cpus[1];
	struct jailhouse_memory mem_regions[13];
	struct jailhouse_irqchip irqchips[1];
	struct jailhouse_pci_device pci_devices[2];
} __attribute__((packed)) config = {
	.cell = {
		.signature = JAILHOUSE_CELL_DESC_SIGNATURE,
		.revision = JAILHOUSE_CONFIG_REVISION,
		.architecture = JAILHOUSE_ARM64,
		.name = "wn-inmate-os2",
		.flags = JAILHOUSE_CELL_PASSIVE_COMMREG |
			JAILHOUSE_CELL_VIRTUAL_CONSOLE_PERMITTED,

		.cpu_set_size = sizeof(config.cpus),
		.num_memory_regions = ARRAY_SIZE(config.mem_regions),
		.num_irqchips = ARRAY_SIZE(config.irqchips),
		.num_pci_devices = ARRAY_SIZE(config.pci_devices),

		/*
		 * Two vPCI devices -> SPI 130 and 131 (INTID 162 and 163).
		 * Both verified unused in the WN dtb.
		 */
		.vpci_irq_base = 130, /* Not include 32 base */

		.console = {
			.address = 0x5a060000,
			.type = JAILHOUSE_CON_TYPE_IMX_LPUART,
			.flags = JAILHOUSE_CON_ACCESS_MMIO |
				 JAILHOUSE_CON_REGDIST_4,
		},
	},

	.cpus = {
		/* core1 only. */
		0x2,
	},

	.mem_regions = {
		/*
		 * ivshmem "demo" regions — the SMRS raft channel. This cell is
		 * dev_id 2, so only the state table (RO), the common RW area and
		 * its own output section are writable; the root cell's section
		 * is read-only from here. Same shape as rpi4-linux-demo.c.
		 */
		{
			.phys_start = WN_IVSHMEM_BASE,
			.virt_start = WN_IVSHMEM_BASE,
			.size = 0x1000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_ROOTSHARED,
		},
		{
			.phys_start = WN_IVSHMEM_BASE + 0x1000,
			.virt_start = WN_IVSHMEM_BASE + 0x1000,
			.size = 0x9000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE |
				JAILHOUSE_MEM_ROOTSHARED,
		},
		{
			.phys_start = WN_IVSHMEM_BASE + 0xa000,
			.virt_start = WN_IVSHMEM_BASE + 0xa000,
			.size = 0x2000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_ROOTSHARED,
		},
		{
			.phys_start = WN_IVSHMEM_BASE + 0xc000,
			.virt_start = WN_IVSHMEM_BASE + 0xc000,
			.size = 0x2000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_ROOTSHARED,
		},
		/* dev_id 2 output section — writable from here */
		{
			.phys_start = WN_IVSHMEM_BASE + 0xe000,
			.virt_start = WN_IVSHMEM_BASE + 0xe000,
			.size = 0x2000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE |
				JAILHOUSE_MEM_ROOTSHARED,
		},
		/* ivshmem-net regions (4 regions, 1MB); this cell is dev_id 1 */
		JAILHOUSE_SHMEM_NET_REGIONS(WN_IVSHMEM_NET_BASE, 1),
		/*
		 * LPUART0 (= ttyLP0, the AP debug console), shared with the root
		 * cell. Both Linux instances write to the same physical UART, so
		 * their kernel logs interleave.
		 *
		 * The board does have a second CPU UART — LPUART1 at 0x5a070000,
		 * IRQ SPI 229, status="okay" in the board dtb with a 13-entry
		 * pinmux group including RTS/CTS, brought out on schematic sheets
		 * 10/32 (balls W33/W29). Giving it to the inmate exclusively would
		 * get rid of the interleaving. It is NOT done by default because
		 * the schematic routes UART1 to its connector through 0R option
		 * resistors, several of them marked _NP (not populated), and that
		 * cannot be attributed reliably from the schematic — so whether
		 * UART1 is actually wired on this build is a hardware question.
		 * Sharing LPUART0 is guaranteed to work; a dead inmate console
		 * would make the 2-node bring-up undebuggable.
		 *
		 * To switch after confirming the connector is populated, change
		 * three things together:
		 *   1. .console.address above      0x5a060000 -> 0x5a070000
		 *   2. this region's phys/virt      0x5a060000 -> 0x5a070000
		 *      and drop JAILHOUSE_MEM_ROOTSHARED (exclusive ownership)
		 *   3. imx8dxl-wn-inmate.dts: serial@5a060000 -> serial@5a070000
		 *      with interrupts = <GIC_SPI 229 IRQ_TYPE_LEVEL_HIGH>
		 * and additionally disable lpuart1 in imx8dxl-wn-jailhouse.dts so
		 * the root Linux does not probe ttyLP1 and fight the inmate for it.
		 */
		{
			.phys_start = 0x5a060000,
			.virt_start = 0x5a060000,
			.size = 0x1000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE |
				JAILHOUSE_MEM_IO | JAILHOUSE_MEM_ROOTSHARED,
		},
		/* RAM (loader alias at virt 0) */
		{
			.phys_start = WN_INMATE_RAM_BASE,
			.virt_start = 0,
			.size = WN_INMATE_LOADER_SIZE,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE |
				JAILHOUSE_MEM_EXECUTE | JAILHOUSE_MEM_LOADABLE,
		},
		/* RAM (main, starts after the 64KB loader alias) */
		{
			.phys_start = WN_INMATE_RAM_BASE + WN_INMATE_LOADER_SIZE,
			.virt_start = WN_INMATE_RAM_BASE + WN_INMATE_LOADER_SIZE,
			.size = WN_INMATE_RAM_SIZE - WN_INMATE_LOADER_SIZE,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE |
				JAILHOUSE_MEM_EXECUTE | JAILHOUSE_MEM_DMA |
				JAILHOUSE_MEM_LOADABLE,
		},
		/* communication region */
		{
			.virt_start = 0x80000000,
			.size = 0x00001000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE |
				JAILHOUSE_MEM_COMM_REGION,
		},
	},

	.irqchips = {
		/* GIC — the two vPCI interrupts, INTID 162 and 163 */
		{
			.address = 0x51a00000,
			.pin_base = 160,
			.pin_bitmap = {
				(0x1 << (162 - 160)) | (0x1 << (163 - 160)),
			},
		},
	},

	.pci_devices = {
		{ /* IVSHMEM 0000:00:00.0 (SMRS raft channel) */
			.type = JAILHOUSE_PCI_TYPE_IVSHMEM,
			.domain = 0,
			.bdf = 0 << 3,
			.bar_mask = JAILHOUSE_IVSHMEM_BAR_MASK_INTX,
			.shmem_regions_start = 0,
			/*
			 * MUST be 2: SMRS derives the peer id from the node id
			 * with IVSHMEM_DEV_ID(nid) = (nid & 1) ? 2 : 0
			 * (raft/raft.h). Root cell = even node -> 0,
			 * inmate = odd node -> 2.
			 */
			.shmem_dev_id = 2,
			.shmem_peers = 3,
			.shmem_protocol = JAILHOUSE_SHMEM_PROTO_UNDEFINED,
		},
		{ /* IVSHMEM 0000:00:01.0 (networking) */
			.type = JAILHOUSE_PCI_TYPE_IVSHMEM,
			.domain = 0,
			.bdf = 1 << 3,
			.bar_mask = JAILHOUSE_IVSHMEM_BAR_MASK_INTX,
			.shmem_regions_start = 5,
			.shmem_dev_id = 1,
			.shmem_peers = 2,
			.shmem_protocol = JAILHOUSE_SHMEM_PROTO_VETH,
		},
	},
};
