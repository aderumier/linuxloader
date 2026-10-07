// The host's network adapter a game's link goes through ([Network]
// NIC_NAME), read only: the games' cabinet network (eth0, its address) is
// always simulated, and no game command may change a real adapter.

#ifndef HOST_NIC_H
#define HOST_NIC_H

// NIC_NAME's IPv4 address, mask and MAC (Linux: the interface's name;
// Windows: the adapter's name, as in the network settings, its GUID or its
// description). 0 if NIC_NAME is not set or has no IPv4 address.
int hostNicAddress(unsigned char address[4], unsigned char mask[4], unsigned char mac[6]);

// A shell command that would change a host adapter, its addresses or its
// routes (ifconfig <interface> <settings>, route add/del, ip ... add/del/
// set...): never run, the game told it worked.
int hostNicChangingCommand(const char *command);

#endif
