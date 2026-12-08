/*
 * Jailhouse, a Linux-based partitioning hypervisor
 *
 * Minimal bare-metal inmate cell for the WN board (i.MX8DXL B0) — takes A35
 * core1 away from the root cell and runs nothing but a demo payload
 * (inmates/demos/arm64/gic-demo.bin).
 *
 * Purpose: the cheapest possible proof that Jailhouse can enable on this board
 * and that the SCU/SCFW really lets core1 be handed over via PSCI, before any
 * effort goes into an inmate Linux + ivshmem + SMRS. If `jailhouse enable`
 * prints "Initializing Jailhouse hypervisor ... on 2 CPUs", this cell starts,
 * and the root Linux stays alive, the architectural risk is gone.
 *
 * Derived from configs/arm64/imx8dxl-inmate-demo.c (NXP, Alice Guo).
 * Differences from that file:
 *   - memory moved into the WN reserved block (see imx8dxl-wn.c for the map)
 *   - shmem_peers 1 -> 3, to agree with the root cell (a dev_id of 2 with only
 *     1 peer is self-contradictory)
 *   - PCI domain 1, matching root vPCI and separate from native PCIe domain 0
 *   - the AARCH32 variant is dropped; SMRS is aarch64 only
 *
 * This work is licensed under the terms of the GNU GPL, version 2.  See
 * the COPYING file in the top-level directory.
 */

#include <jailhouse/types.h>
#include <jailhouse/cell-config.h>

/* Keep in sync with imx8dxl-wn.c */
#define WN_INMATE_RAM_BASE	0xd0000000
#define WN_IVSHMEM_BASE		0xfd900000

struct {
	struct jailhouse_cell_desc cell;
	__u64 cpus[1];
	struct jailhouse_memory mem_regions[8];
	struct jailhouse_irqchip irqchips[1];
	struct jailhouse_pci_device pci_devices[1];
} __attribute__((packed)) config = {
	.cell = {
		.signature = JAILHOUSE_CELL_DESC_SIGNATURE,
		.revision = JAILHOUSE_CONFIG_REVISION,
		.name = "wn-inmate-demo",
		.architecture = JAILHOUSE_ARM64,
		.flags = JAILHOUSE_CELL_PASSIVE_COMMREG,

		.cpu_set_size = sizeof(config.cpus),
		.num_memory_regions = ARRAY_SIZE(config.mem_regions),
		.num_irqchips = ARRAY_SIZE(config.irqchips),
		.num_pci_devices = ARRAY_SIZE(config.pci_devices),
		/* SPI 130 -> INTID 162; unused in the WN dtb (verified). */
		.vpci_irq_base = 130, /* Not include 32 base */
		.console = {
			.address = 0x5a060000,
			.type = JAILHOUSE_CON_TYPE_IMX_LPUART,
			.flags = JAILHOUSE_CON_ACCESS_MMIO |
				 JAILHOUSE_CON_REGDIST_4,
		},
	},

	.cpus = {
		/* core1 only — core0 stays with the root cell. */
		0x2,
	},

	.mem_regions = {
		/* ivshmem "demo" regions, shared with the root cell */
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
		/* this cell is dev_id 2 -> its own output section is writable */
		{
			.phys_start = WN_IVSHMEM_BASE + 0xe000,
			.virt_start = WN_IVSHMEM_BASE + 0xe000,
			.size = 0x2000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE |
				JAILHOUSE_MEM_ROOTSHARED,
		},
		/*
		 * LPUART0 (= ttyLP0, the AP debug console), shared with root so
		 * gic-demo's output lands on the console you are already watching.
		 * Interleaving is irrelevant here — the demo prints a handful of
		 * lines and the whole point is just "core1 is alive".
		 * (A second CPU UART exists, LPUART1 at 0x5a070000; see
		 * imx8dxl-wn-inmate-linux.c for why it is not used by default.)
		 */
		{
			.phys_start = 0x5a060000,
			.virt_start = 0x5a060000,
			.size = 0x1000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE |
				JAILHOUSE_MEM_IO | JAILHOUSE_MEM_ROOTSHARED,
		},
		/* RAM — 1MB at the base of the inmate area, loaded at virt 0 */
		{
			.phys_start = WN_INMATE_RAM_BASE,
			.virt_start = 0,
			.size = 0x00100000,
			.flags = JAILHOUSE_MEM_READ | JAILHOUSE_MEM_WRITE |
				JAILHOUSE_MEM_EXECUTE | JAILHOUSE_MEM_LOADABLE,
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
		/* GIC — only the vPCI interrupt (INTID 162) is taken from root */
		{
			.address = 0x51a00000,
			.pin_base = 160,
			.pin_bitmap = {
				0x1 << (130 + 32 - 160), /* INTID 162 */
			},
		},
	},

	.pci_devices = {
		{ /* IVSHMEM 0001:00:00.0 */
			.type = JAILHOUSE_PCI_TYPE_IVSHMEM,
			.domain = 1,
			.bdf = 0 << 3,
			.bar_mask = JAILHOUSE_IVSHMEM_BAR_MASK_INTX,
			.shmem_regions_start = 0,
			.shmem_dev_id = 2,
			.shmem_peers = 3,
			.shmem_protocol = JAILHOUSE_SHMEM_PROTO_UNDEFINED,
		},
	},
};
