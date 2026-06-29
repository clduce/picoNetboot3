#ifndef _LWIPOPTS_H_
#define _LWIPOPTS_H_

/* No OS – single-threaded bare-metal poll loop */
#define NO_SYS                  1
#define LWIP_SOCKET             0
#define LWIP_NETCONN            0

/* Memory */
#define MEM_ALIGNMENT           4
#define MEM_SIZE                (16 * 1024)
#define MEMP_NUM_PBUF           16
#define MEMP_NUM_UDP_PCB        4
#define MEMP_NUM_TCP_PCB        0
#define MEMP_NUM_TCP_PCB_LISTEN 0
#define MEMP_NUM_TCP_SEG        0

/* Pbuf pool – must accommodate TC6LwIP_MTU (1536) plus Ethernet/IP headers */
#define PBUF_POOL_SIZE          8
#define PBUF_POOL_BUFSIZE       1600

/* Protocol support */
#define LWIP_ETHERNET           1
#define LWIP_ARP                1
#define LWIP_IPV4               1
#define LWIP_UDP                1
#define LWIP_TCP                0
#define LWIP_ICMP               1
#define LWIP_DNS                0
#define LWIP_DHCP               0

/* Misc */
#define LWIP_NETIF_HOSTNAME     1
#define LWIP_STATS              0

#endif /* _LWIPOPTS_H_ */
