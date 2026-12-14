# Studio control
- AC-01 USB serial and BLE complete name share 12 factory hex digits, no identity from short names. Verify descriptors and host vectors.
- AC-02 USB 80 22 returns 80 64 valid mac[6]. USB 80 23 A5 01 pattern level locate returns 80 65 ok pattern level. BLE COMMAND 31 identity, 30 01 pattern level locate (local key held), replies without USB echo, 64/65 magic. FF keeps a field. No Flash saves, no UART/DAP grants.
- AC-03 Build VCP and central, verify IRQ, protocol, rendering tests. Hardware requires separate acceptance.
- AC-04 Studio gates writes by explicit capability and target ID, checks ACK and rejects ambiguous devices.