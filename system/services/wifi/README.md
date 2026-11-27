# Wi-Fi network diagnostics

Enable `DeepStoa Wi-Fi -> Ping gateway and www.baidu.com once after obtaining IP`
in `idf.py menuconfig`, then build and flash the application. The current local
sdkconfig enables this option for the requested board test; its Kconfig default
is off.

After the first GOT_IP event per boot, a background task logs the station IP,
gateway and DNS server, resolves `www.baidu.com` to IPv4, and sends five ICMP
requests each to the gateway and the resolved Baidu address. `wifi_diag` logs
show replies, latency and final sent/received/loss counts. No credentials are
printed or changed. The diagnostic does not change Wi-Fi power saving or PMF.

Gateway replies check the local path; Baidu replies demonstrate external IP
reachability at that time. DNS success checks name resolution separately.
ICMP timeouts alone do not establish loss of Internet access because networks
can filter ICMP. A successful Baidu ping does not establish GitHub HTTPS access.

Disable the option after the investigation to stop these boot-time probes.
