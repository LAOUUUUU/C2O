# G-utm part 1 (decision 028): host tests for the pure PCI core and the
# PCI boot cases. Included by the root Makefile after mk/display.mk (it
# uses HOSTCXX, HOSTCXXFLAGS and DISP_HB from there). Our own rules.

HOST_TESTS += $(B)/host/test_pci
$(DISP_HB)/pci_core.o: kernel/include/pci.h kernel/include/fdt.h
$(DISP_HB)/virtio_pci_core.o: kernel/include/virtio_pci.h kernel/include/pci.h kernel/include/fdt.h
$(DISP_HB)/msi_core.o: kernel/include/msi.h kernel/include/pci.h kernel/include/fdt.h
$(DISP_HB)/test_pci.o: kernel/include/pci.h kernel/include/fdt.h kernel/include/virtio_pci.h kernel/include/msi.h
$(B)/host/test_pci: $(DISP_HB)/test_pci.o $(DISP_HB)/pci_core.o $(DISP_HB)/virtio_pci_core.o $(DISP_HB)/msi_core.o
	$(HOSTCXX) -fsanitize=address,undefined $^ -o $@
