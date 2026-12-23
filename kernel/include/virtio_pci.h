/* virtio over PCI (G-utm P3, decision 028): finding a virtio function's
 * structures through its vendor capabilities. Pure (host-tested by
 * tests/host/test_pci.c); the transport itself is
 * kernel/drivers/virtio_pci.cpp. Everything here comes from the OASIS
 * virtio 1.3 specification, section 4.1 "Virtio Over PCI Bus" (CSD01,
 * read 2026-12-09, research/g-utm-pci/EXTERNAL-virtio-pci.md). Our own
 * code. */
#ifndef C2O_VIRTIO_PCI_H
#define C2O_VIRTIO_PCI_H
#include <stdint.h>
#include "pci.h"
#ifdef __cplusplus
extern "C" {
#endif

#define VIRTIO_PCI_VENDOR 0x1af4u     /* 4.1.2 */
#define VIRTIO_PCI_CAP_ID 0x09u       /* the vendor-specific capability, 4.1.4 */

/* cfg_type of a virtio capability (4.1.4); every other value is ignored. */
enum { VIRTIO_PCI_COMMON = 1, VIRTIO_PCI_NOTIFY = 2, VIRTIO_PCI_ISR = 3, VIRTIO_PCI_DEVICE = 4 };

/* The common configuration structure (4.1.4.3), offsets by the natural
 * alignment of its fields. 8-bit fields take 8-bit accesses, 16-bit ones
 * aligned 16-bit accesses, 32- and 64-bit ones aligned 32-bit accesses
 * (a 64-bit field as two halves, low first). */
#define VPC_DFSELECT      0    /* le32 device_feature_select */
#define VPC_DF            4    /* le32 device_feature */
#define VPC_GFSELECT      8    /* le32 driver_feature_select */
#define VPC_GF           12    /* le32 driver_feature */
#define VPC_MSIX_CONFIG  16    /* le16 config_msix_vector */
#define VPC_NUM_QUEUES   18    /* le16 num_queues */
#define VPC_STATUS       20    /* u8 device_status */
#define VPC_GENERATION   21    /* u8 config_generation */
#define VPC_Q_SELECT     22    /* le16 queue_select */
#define VPC_Q_SIZE       24    /* le16 queue_size */
#define VPC_Q_MSIX       26    /* le16 queue_msix_vector */
#define VPC_Q_ENABLE     28    /* le16 queue_enable */
#define VPC_Q_NOTIFY_OFF 30    /* le16 queue_notify_off */
#define VPC_Q_DESC       32    /* le64 queue_desc */
#define VPC_Q_DRIVER     40    /* le64 queue_driver */
#define VPC_Q_DEVICE     48    /* le64 queue_device */
#define VPC_MIN_LEN      56    /* everything we touch */

/* ISR status bits (4.1.4.5); reading the byte clears it and lowers INTx. */
#define VIRTIO_PCI_ISR_QUEUE  1u
#define VIRTIO_PCI_ISR_CONFIG 2u

struct virtio_pci_region {
    uint8_t bar;           /* 0-5 */
    uint32_t off, len;     /* inside that BAR */
};

struct virtio_pci_layout {
    struct virtio_pci_region common, notify, isr, device;
    uint32_t notify_mult;  /* notify_off_multiplier: 0 or an even power of two */
    int has_device;        /* a device-specific structure (virtio-rng has none) */
};

/* The virtio device type of a PCI function (4.1.2): 0x1040 + type for
 * modern devices, the transitional ids from the spec's table, 0 for
 * anything else. */
uint32_t virtio_pci_type(uint16_t vendor, uint16_t device);

/* The first usable capability of each type (4.1.4.1: drivers use the first
 * they support, ignore unknown types and bigger cap_len): its BAR a placed
 * memory BAR of f, the structure inside it, the alignment and the minimum
 * length the spec asks for (common 4-aligned and VPC_MIN_LEN long, notify
 * 2-aligned with a multiplier of 0 or an even power of two, ISR at least a
 * byte, device 4-aligned). Common, notify and ISR are required: 0, or -1. */
int virtio_pci_find(const struct pci_cfg *c, const struct pci_func *f, struct virtio_pci_layout *l);

/* For the boot tests (c2o.test=msix-refuse-*), set before any driver
 * starts: these vectors are asked for past the table's end, which the
 * device refuses: bit 0 the configuration's, bit 1 + n queue n's. */
extern uint32_t virtio_pci_refuse;

/* Where queue notify offset qoff writes (4.1.4.4): *off inside the notify
 * BAR, 0; or -1 if the 2-byte write would leave the notify structure. */
int virtio_pci_notify_at(const struct virtio_pci_layout *l, uint16_t qoff, uint32_t *off);

#ifdef __cplusplus
}
#endif
#endif
