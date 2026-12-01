# The client side of pc_tray_v1, for pc-tray and pc-tray-x11.
$(OUT)/pc-tray-v1-client-protocol.h: $(PROTOCOL_DIR)/pc-tray-v1.xml
	@mkdir -p $(OUT)
	wayland-scanner client-header $< $@

$(OUT)/pc-tray-v1-protocol.c: $(PROTOCOL_DIR)/pc-tray-v1.xml
	@mkdir -p $(OUT)
	wayland-scanner private-code $< $@

$(OUT)/pc-tray-v1-protocol.o: $(OUT)/pc-tray-v1-protocol.c
	$(CC) -c -O2 -o $@ $<

clean:
	rm -rf $(OUT)

.PHONY: clean
