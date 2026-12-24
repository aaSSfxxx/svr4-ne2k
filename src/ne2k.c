#include <sys/types.h>
#include <sys/param.h>
#include <sys/cmn_err.h>
#include <sys/stropts.h>
#include <sys/stream.h>
#include <sys/ddi.h>
#include <sys/socket.h>
#include <sys/dlpi.h>
#include <sys/errno.h>
#include <net/if.h>
#include <net/strioc.h>
#include "sys/ne2k.h"

extern struct ne2k_device devs[];
extern struct ne2k_handle handles[];
extern int num_devs;

extern unsigned char inb(unsigned int addr);
extern void outb(unsigned int addr, unsigned char val);
extern void bcopy(void*, void*, int);

int ne2kdevflag = D_NEW;

#ifdef NE2KDEBUG
#define DBGPRINT(x) printf x
#else
#define DBGPRINT(x)
#endif

/* Read I/O register addresses */
#define COMMAND 0
#define CLDA0 	1
#define CLDA1 	2
#define BNRY  	3
#define TSR   	4
#define NCR   	5
#define ISR		7
#define CRDA0	8
#define CRDA1	9
#define RSR		12
#define DCR		14
#define IMR		15
#define RESET	0x1f

/* Write I/O register addresses */
#define STARTPG	1
#define ENDPG	2
#define BNDRY	3
#define TPSR	4
#define TCNTLO	5
#define	TCNTHI	6
#define RSARLO	8
#define RSARHI	9
#define RCNTLO	10
#define RCNTHI	11
#define RXCR	12
#define TXCR	13

#define PAGE1_PHYS   1
#define PAGE1_CURPAG 7
#define PAGE1_MULT   8

/* Control register commands */
#define CMD_STOP		1
#define CMD_START 		2
#define CMD_TRANSMIT		4
#define CMD_RREAD		8
#define CMD_RWRITE		16
#define CMD_NODMA		32
#define CMD_PAGE0		0 
#define CMD_PAGE1		64
#define CMD_PAGE2		128

/* Interrupt status code */
#define INTR_RX			1
#define INTR_TX			2
#define INTR_RX_ERR		4
#define	INTR_TX_ERR		8
#define INTR_OVER		16
#define	INTR_COUNTERS	32
#define INTR_RDC		64
#define INTR_RESET		128
#define TX_STARTPG      64
#define RBUF_STARTPG	70
#define RBUF_ENDPG		96

#define PKTSZ	(3*256)
#define HIWAT		(32*PKTSZ)
#define LOWAT		(8*PKTSZ)
#define MAXPKT	1500

static char* hexchrs[] = {
    "0","1","2","3","4","5","6","7","8",
    "9","a","b","c","d","e","f"
};

static unchar broadcast_addr[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

/* STREAMS queue definition */
static struct module_info minfo[DRVR_INFO_SZ] = {
     ENETM_ID, "ne2k", 0, MAXPKT, HIWAT, LOWAT,
     ENETM_ID, "ne2k", 0, MAXPKT, HIWAT, LOWAT,
     ENETM_ID, "ne2k", 0, MAXPKT, HIWAT, LOWAT,
  };

int queueopen(), queueclose(), queuewput(), queuewsrv(), queuersrv();

static struct qinit read_queue = {
    NULL, queuersrv, queueopen, queueclose, NULL, &minfo[IQP_RQ], NULL,
};

static struct qinit write_queue = {
    queuewput, queuewsrv, NULL, NULL, NULL, &minfo[IQP_WQ], NULL,
};

struct streamtab ne2kinfo = { &read_queue, &write_queue, NULL, NULL };

static struct ne2k_device *find_device(int irq)
{
    int i;
    for(i = 0; i < num_devs; i++) {
        if(devs[i].irq == irq) {
            return devs + i;
        }
    }
    return (void*)0;
}

static void print_macaddr(unsigned char s[])
{
    int i;
    for(i = 0; i < 6; i++) {
        printf("%s%s%s", hexchrs[s[2*i] >> 4 & 0xf], hexchrs[s[2*i] & 0xf],
             (i != 5) ? ":" : "");
    }
    printf("\n");
}

void ne2kinit() {
    int i, j;
    int iobase;
    unsigned char prom[32];

    for(i = 0; i < num_devs; i++) {
        DBGPRINT(("ne2k: Device configured at irq %d io %x, major %d\n", 
            devs[i].irq, devs[i].io_base, devs[i].devmajor));
        iobase = devs[i].io_base;
    
        /* Perform a card reset */
        outb(iobase+RESET, inb(iobase+RESET));
        while((inb(iobase+ISR) & 0x80) == 0);

        /* Stop the card and configure read address buffer and size */
        outb(iobase, CMD_PAGE0 | CMD_STOP | CMD_NODMA);
        outb(iobase+DCR, 0x58);
        outb(iobase+RSARHI, 0);
        outb(iobase+RSARLO, 0);
        outb(iobase+RCNTHI, 0);
        outb(iobase+RCNTLO, 32);

        /* Start again the card and read the EEPROM data */
        outb(iobase, CMD_PAGE0 | CMD_START | CMD_RREAD | CMD_NODMA);
        for(j = 0; j < 32; j++) {
            prom[j] = inb(iobase+0x10);
        }
        if(prom[28] != 0x57 || prom[30] != 0x57) {
            cmn_err(CE_WARN, "ne2k: Invalid NE2000 I/O address");
            devs[i].is_valid = 0;
            continue;
        }
        devs[i].is_valid = 1;
        devs[i].fhandle_idx = i * devs[i].n_minors;
        printf("ne2k: card MAC address is ");
        print_macaddr(prom); 
    
        /* Set ring buffer page offsets */
        devs[i].curpage = RBUF_STARTPG + 1;
        outb(iobase+STARTPG, RBUF_STARTPG);
        outb(iobase+BNDRY, RBUF_STARTPG);
        outb(iobase+ENDPG, RBUF_ENDPG);

        /* Configure TX and RX parameters */
        outb(iobase+RXCR, 0x6);
        outb(iobase+TXCR, 0);

        /* Switch to page 1 and write MAC address */
        outb(iobase, CMD_PAGE1 | CMD_STOP | CMD_NODMA);
        for(j = 0; j < 6; j++) {
            outb(iobase + PAGE1_PHYS + j, prom[2*j]);
            devs[i].mac_addr[j] = prom[2*j];
        }
        for(j = 0; j < 8; j++) {
            outb(iobase + PAGE1_MULT + j, 0xff);
        }
    
        outb(iobase + PAGE1_CURPAG, devs[i].curpage);

        /* Switch to page 0 and configure parameters */
        outb(iobase, CMD_START | CMD_PAGE0 | CMD_NODMA);
        /* Mask interrupts */
        outb(iobase+ISR, 0xff);
        outb(iobase+IMR, 0x1f);
    }
}

static
void read_packet(struct ne2k_device *dev, int len) {
    mblk_t *mb;
    int iobase, i, count;
    struct ne2k_handle *h;
    char buf[2048];

    DBGPRINT(("Get packet of %d bytes\n", len));
    if(len > 2048) {
        cmn_err(CE_WARN, "!Packet too big (%d bytes) received !", len);
        return;
    }
    iobase = dev->io_base;
    outb(iobase, CMD_PAGE0 | CMD_START | CMD_NODMA);
    outb(iobase + RSARHI, dev->curpage);
    outb(iobase + RSARLO, 4);
    outb(iobase + RCNTHI, len >> 8);
    outb(iobase + RCNTLO, len & 0xff);
    outb(iobase, CMD_PAGE0 | CMD_START | CMD_NODMA | CMD_RREAD);
    for(i = 0; i < len; i++) {
        buf[i] = inb(iobase + 0x10);
    }
    count = 0;
    for(i = 0; i < dev->n_minors; i++) {
        h = &handles[dev->fhandle_idx + i];
        if(h->queue == NULL || h->state != DL_IDLE) continue;
        DBGPRINT(("ne2k: Found queue at index %d\n", i));
        
        mb = allocb(len, BPRI_MED);
        if(mb == NULL) {
            cmn_err(CE_WARN, "!ne2k: Not enough memory to allocate transmit buffer");
            return;
        }
        bcopy(buf, mb->b_wptr, len);
        mb->b_wptr += len;
        /* Enque the message to be processed by the service queue */	
        putq(h->queue, mb);
        count++;
    }
}

static
void write_packet(struct ne2k_handle *handle, mblk_t *mb) {
    int iobase, len, tx_len, i, oldlevel;
    struct ne2k_device *dev = handle->dev;
    unsigned char curpage;
    dl_unitdata_req_t *dlp;
    mblk_t *data_blk;
    /* Sanity checks */
    dlp = (dl_unitdata_req_t*)mb->b_rptr;
    if(mb->b_datap->db_type != M_PROTO || dlp->dl_primitive != DL_UNITDATA_REQ) {
        cmn_err(CE_WARN, "!ne2k: Invalid message, must be M_PROTO with DL_UNITDATA_REQ");
        return;
    }
    len = msgdsize(mb->b_cont);
    if(len > 1500) {
        cmn_err(CE_WARN, "!ne2k: Packet too big (%d bytes) to send !", len);
        return;
    }

    tx_len = len + 14;
    if(tx_len < 60) {
        tx_len = 60;
    }

    oldlevel = splstr();
    iobase = dev->io_base;

    /* Wait for transmission to complete */
    while(inb(iobase + COMMAND) & CMD_TRANSMIT);

    /* Configure transmission */
    outb(iobase, CMD_PAGE0 | CMD_START | CMD_NODMA);
    outb(iobase + ISR, INTR_RDC);
    outb(iobase + RSARHI, TX_STARTPG);
    outb(iobase + RSARLO, 0);
    outb(iobase + RCNTHI, tx_len >> 8);
    outb(iobase + RCNTLO, tx_len & 0xff);
    outb(iobase, CMD_PAGE0 | CMD_START | CMD_RWRITE | CMD_NODMA);

    /* Write destination address */
    for(i = 0; i < 6; i++) {
        outb(iobase + 0x10, mb->b_rptr[dlp->dl_dest_addr_offset + i]);
    }
    /* Write source address */
    for(i = 0; i < 6; i++) {
        outb(iobase + 0x10, dev->mac_addr[i]);
    }
    /* Write SAP in big endian */
    outb(iobase + 0x10, (handle->sap >> 8) & 0xff);
    outb(iobase + 0x10, handle->sap & 0xff);
    /* Write the M_DATA associated packet and associated buffers */
    data_blk = mb->b_cont;
    while(data_blk) {
        for(i = 0; i < data_blk->b_wptr - data_blk->b_rptr; i++) {
            outb(iobase + 0x10, data_blk->b_rptr[i]);
        }
        data_blk = data_blk->b_cont;
    }
    for(i = len + 14; i < tx_len; i++) {
        outb(iobase + 0x10, 0);
    }
    /* Wait for remote DMA to complete */
    while((inb(iobase + ISR) & INTR_RDC) == 0);
    outb(iobase + ISR, INTR_RDC);

    /* Trigger transmission */
    outb(iobase + TPSR, TX_STARTPG);
    outb(iobase + TCNTLO, tx_len & 0xff);
    outb(iobase + TCNTHI, tx_len >> 8);
    outb(iobase, CMD_PAGE0 | CMD_START | CMD_TRANSMIT | CMD_NODMA);

    splx(oldlevel);
}

static
void handle_rx_pkt(struct ne2k_device *dev) {
    unsigned int iobase, len, boundary;
    unsigned char curpage, rsr, next, flag;
    iobase = dev->io_base;
    /* Read current page from buffer ring */
    outb(iobase, CMD_PAGE1 | CMD_START | CMD_NODMA);
    curpage = inb(iobase + PAGE1_CURPAG);

    while(dev->curpage != curpage) {
        /* Return to page 0 and read data from buffer ring */
        outb(iobase, CMD_PAGE0 | CMD_START | CMD_NODMA);
        outb(iobase + RSARHI, dev->curpage);
        outb(iobase + RSARLO, 0);
        outb(iobase + RCNTHI, 0);
        outb(iobase + RCNTLO, 4);
        outb(iobase, CMD_PAGE0 | CMD_START | CMD_NODMA | CMD_RREAD);
        rsr = inb(iobase + 0x10);
        next = inb(iobase + 0x10);
        len = inb(iobase + 0x10) + (inb(iobase + 0x10) << 8);
        DBGPRINT(("ne2k: rsr = %x cur = %d next = %d len = %d, "
            "boundary = %d, thiscur = %d\n",
            rsr, curpage, next, len-4, inb(iobase + BNDRY),
            dev->curpage));
        if(next == 0xff) {
            cmn_err(CE_WARN, "!ne2k: Invalid next ! Marking card invalid");
            dev->is_valid = 0;
            break;
        }
        read_packet(dev, len - 4);
        dev->curpage = next;
    
        /* Read current page from buffer ring */
        outb(iobase, CMD_PAGE1 | CMD_START | CMD_NODMA);
        curpage = inb(iobase + PAGE1_CURPAG);
    }
    /* Compute new boundary and cur page */
    boundary = dev->curpage;
    outb(iobase, CMD_PAGE0 | CMD_START | CMD_NODMA);
    outb(iobase + BNDRY, boundary);
}

void ne2kintr(int irq)
{
    struct ne2k_device *dev;
    unsigned char c;

    /* Find the device given the IRQ number */
    dev = find_device(irq);
    if(!dev || !dev->is_valid) {
        cmn_err(CE_WARN, "ne2k: Invalid device for IRQ %d", irq);
        return;
    }
    /* Switch to page 0 */
    outb(dev->io_base, CMD_PAGE0 | CMD_START | CMD_NODMA);

    /* Read the interrupt status register */
    c = inb(dev->io_base + ISR);
    outb(dev->io_base + ISR, 0xff);
    if(c & INTR_RX) {
        handle_rx_pkt(dev);
    }
}

/* Called by STREAMS to open a new device for the board */
int
queueopen(q, dev, flag, sflag, credp)
queue_t *q;
dev_t *dev;
int flag, sflag;
struct cred *credp;
{
    major_t devmajor;
    minor_t devminor;
    int i, oldlevel;
    struct ne2k_device *d_dev;

    /* Get major number for opened device and check it belongs to our
       driver */
    DBGPRINT(("queueopen(%x %x %x %x %x) called\n", q, dev, flag, sflag, credp));
    devmajor = getemajor(*dev);
    d_dev = NULL;
    for(i = 0; i < num_devs; i++) {
        if(devs[i].devmajor == devmajor) {
            d_dev = devs + i;
            break;
        }	
    }

    if(d_dev == NULL) {
        cmn_err(CE_WARN, "ne2k: trying to open major that doesn't exist");
        return ECHRNG;
    }

    /* Disable interrupts to open the device */
    oldlevel = splstr();

    if(sflag & CLONEOPEN) {
        for(devminor = 0; devminor < d_dev->n_minors; devminor++) {
            if(handles[d_dev->fhandle_idx + devminor].queue == NULL) {
                break;	
            }
        }
    }
    else {
        devminor = geteminor(*dev);
    }

    /* If the queue is already opened, return the device */
    if(q->q_ptr) {
        DBGPRINT(("Queue already opened\n"));
        *dev = makedevice(devmajor, devminor);
        splx(oldlevel);
        return 0;
    }

    /* Save current handle information into queue information */
    q->q_ptr = &handles[d_dev->fhandle_idx + devminor];
    WR(q)->q_ptr = q->q_ptr;

    handles[d_dev->fhandle_idx + devminor].dev = d_dev;
    handles[d_dev->fhandle_idx + devminor].queue = q;
    handles[d_dev->fhandle_idx + devminor].state = DL_UNBOUND;
    handles[d_dev->fhandle_idx + devminor].sap = 0;
    splx(oldlevel);
    *dev = makedevice(devmajor, devminor);
    return 0;
}

/* Closes a handle */
int queueclose(queue_t *q)
{
    struct ne2k_handle *handle;
    int i;

    DBGPRINT(("ne2k: closing handle\n"));
    handle = (struct ne2k_handle*)q->q_ptr;
    handle->queue = NULL;
    q->q_ptr = NULL;
    return 0;
}

int queuersrv(queue_t *q)
{
    mblk_t *blk, *ctl_blk;
    register union DL_primitives *dlp;
    struct ne2k_handle *handle;
    unsigned short sap_net;

    handle = (struct ne2k_handle*)q->q_ptr;
    DBGPRINT(("Read service queue called\n"));

    /* Process enqued messages we got from the network card from the interrupt
     * We need to add a LLC control message in order for the packet to be
     * processed by the upper IP layer */
    while((blk = getq(q)) != NULL) {
        /* Check if we can put the message on the next queue */
        if (blk->b_datap->db_type < QPCTL && !canput(q->q_next)) {
            putbq(q, blk);   /* Put back on queue and trigger back-enabling */
            return 0;
        }

        if(handle->state != DL_IDLE) {
            cmn_err(CE_WARN, "!ne2k: Received packet on unbound handle");
            freemsg(blk);
            continue;
        }
        sap_net = blk->b_rptr[12] << 8 | blk->b_rptr[13];
        if(sap_net != handle->sap) {
            freemsg(blk);
            continue;
        }
        ctl_blk = allocb(DL_UNITDATA_IND_SIZE + 2*6, BPRI_MED);
        if(!ctl_blk) {
            cmn_err(CE_WARN, "!ne2k: Couldn't allocate buffer for control packet");
            freemsg(blk);
            continue;
        }
        ctl_blk->b_datap->db_type = M_PROTO;
        dlp = (union DL_primitives*)ctl_blk->b_rptr;
        
        /*  Create a DL_UNITDATA_IND message, with control part containing the
         *  source and destination MAC addresses. IP stack does not seem to
         *  make use of it in SVR4 sources but control message seems to be
         *  required anyways 
         */	
        dlp->unitdata_ind.dl_primitive = DL_UNITDATA_IND;
        dlp->unitdata_ind.dl_dest_addr_length = 6;
        dlp->unitdata_ind.dl_src_addr_length = 6;
        dlp->unitdata_ind.dl_dest_addr_offset = DL_UNITDATA_IND_SIZE;
        dlp->unitdata_ind.dl_src_addr_offset = DL_UNITDATA_IND_SIZE + 6;
        bcopy(blk->b_rptr, ctl_blk->b_rptr + DL_UNITDATA_IND_SIZE, 6);
        bcopy(blk->b_rptr + 6, ctl_blk->b_rptr + DL_UNITDATA_IND_SIZE + 6, 6);
        blk->b_rptr += 14;
        ctl_blk->b_wptr = ctl_blk->b_rptr + DL_UNITDATA_IND_SIZE + 2*6;
        linkb(ctl_blk, blk);
        putnext(q, ctl_blk);
    }
    return 0;
}

static
void process_unitdata_req(queue_t *q, mblk_t *blk)
{
    struct ne2k_handle *handle;
    mblk_t *ctl_blk;
    handle = (struct ne2k_handle*)q->q_ptr;
    if(handle->state != DL_IDLE) {
        cmn_err(CE_WARN, "!ne2k: Received DL_UNITDATA_REQ on unbound handle");
        return;
    }
    write_packet(handle, blk);
}
/**
 * Processes a DLPI information request (DL_INFO_REQ)
 */
static 
void process_info_req(queue_t *q, mblk_t *blk)
{
    struct ne2k_handle *handle;
    dl_info_ack_t *dlp;
    struct ne2k_device *dev;
    mblk_t *ctl_blk;
#if DLPI_VERSION_2
    size_t size = sizeof(dl_info_ack_t) + 8 + 6; /* Struct + DLSAP(8) + Brdcst(6) */
#else
    size_t size = sizeof(dl_info_ack_t) + 8; /* Struct + DLSAP(8) */
#endif
    unsigned short sap_net;

    handle = (struct ne2k_handle*)q->q_ptr;
    dev = handle->dev;

    ctl_blk = allocb(size, BPRI_MED);
    if(!ctl_blk) {
        cmn_err(CE_WARN, "!ne2k: Couldn't allocate buffer for control packet");
        return;
    }
    ctl_blk->b_datap->db_type = M_PCPROTO;
    dlp = (dl_info_ack_t*)ctl_blk->b_rptr;
    
    /* Initialize the DL_INFO_ACK primitive */
    ctl_blk->b_datap->db_type = M_PCPROTO;
    bzero(ctl_blk->b_rptr, size);

    dlp = (dl_info_ack_t *)ctl_blk->b_rptr;
    dlp->dl_primitive = DL_INFO_ACK;
    dlp->dl_max_sdu = 1500;
    dlp->dl_min_sdu = 46;
    dlp->dl_addr_length = 8;
    dlp->dl_mac_type = DL_ETHER;
    dlp->dl_current_state = handle->state;
    dlp->dl_service_mode = DL_CLDLS;
    dlp->dl_provider_style = DL_STYLE1;
#ifdef DLPI_VERSION_2
    dlp->dl_sap_length = -2;
    dlp->dl_version = DL_VERSION_2;
#endif

    /* Increment b_wptr to the end of the dl_info_ack_t structure */
    ctl_blk->b_wptr += sizeof(dl_info_ack_t);

    /* Add the DLSAP address (6 octets MAC + 2 octets SAP) to the current position of b_wptr */
    dlp->dl_addr_offset = ctl_blk->b_wptr - ctl_blk->b_rptr;
    bcopy(handle->dev->mac_addr, ctl_blk->b_wptr, 6);
    ctl_blk->b_wptr += 6;

    /* If we are in the idle state, we add the SAP */
    bcopy(&sap_net, ctl_blk->b_wptr, 2);
    *ctl_blk->b_wptr = (handle->sap >> 8) & 0xff;
    *(ctl_blk->b_wptr + 1) = handle->sap & 0xff;
    ctl_blk->b_wptr += 2;

#ifdef DLPI_VERSION_2
    /* Add the broadcast address (6 octets) to the end */
    dlp->dl_brdcst_addr_offset = ctl_blk->b_wptr - ctl_blk->b_rptr;
    dlp->dl_brdcst_addr_length = 6;
    bcopy(broadcast_addr, ctl_blk->b_wptr, 6);
    ctl_blk->b_wptr += 6;
#endif

    qreply(q, ctl_blk);
}

static
void process_dl_bind_req(queue_t *q, mblk_t *blk)
{
    struct ne2k_handle *handle;
    union DL_primitives *dlp;
    mblk_t *ctl_blk;

    handle = (struct ne2k_handle*)q->q_ptr;
    dlp = (union DL_primitives*)blk->b_rptr;

    /* Check if the SAP is valid */
    if(
      dlp->bind_req.dl_sap != 0x0800
      && dlp->bind_req.dl_sap != 0x0806
      && dlp->bind_req.dl_sap != 0x8035) {
        cmn_err(CE_WARN, "!ne2k: Invalid SAP %x requested", dlp->bind_req.dl_sap);
        ctl_blk = allocb(sizeof(dl_error_ack_t), BPRI_MED);
        if (!ctl_blk) {
            cmn_err(CE_WARN, "!ne2k: Cannot allocate error ack buffer for SAP %x", dlp->bind_req.dl_sap);
            return;
        }
        ctl_blk->b_datap->db_type = M_PCPROTO;
        bzero(ctl_blk->b_rptr, sizeof(dl_error_ack_t));
        ((dl_error_ack_t *)ctl_blk->b_rptr)->dl_primitive = DL_ERROR_ACK;
        ((dl_error_ack_t *)ctl_blk->b_rptr)->dl_error_primitive = DL_BIND_REQ;
        ((dl_error_ack_t *)ctl_blk->b_rptr)->dl_errno = DL_BADSAP;
        ctl_blk->b_wptr += sizeof(dl_error_ack_t);
        qreply(q, ctl_blk);
        return;
    }

    /* Save the SAP and change state to bound */
    handle->sap = dlp->bind_req.dl_sap;
    handle->state = DL_IDLE;

    /* Send a DL_BIND_ACK message back to the user */
    ctl_blk = allocb(DL_BIND_ACK_SIZE + 8, BPRI_MED);
    if(!ctl_blk) {
        cmn_err(CE_WARN, "!ne2k: Couldn't allocate buffer for control packet");
        return;
    }
    ctl_blk->b_datap->db_type = M_PCPROTO;
    dlp = (union DL_primitives*)ctl_blk->b_rptr;

    dlp->bind_ack.dl_primitive = DL_BIND_ACK;
    dlp->bind_ack.dl_sap = handle->sap;
    dlp->bind_ack.dl_addr_length = 8; /* MAC + SAP */
    dlp->bind_ack.dl_addr_offset = sizeof(dl_bind_ack_t);

    /* Add the MAC address and SAP to the end of the message */
    bcopy(handle->dev->mac_addr, ctl_blk->b_rptr + sizeof(dl_bind_ack_t), 6);
    ctl_blk->b_rptr[sizeof(dl_bind_ack_t) + 6] = (handle->sap >> 8) & 0xff;
    ctl_blk->b_rptr[sizeof(dl_bind_ack_t) + 7] = handle->sap & 0xff;

    ctl_blk->b_wptr += sizeof(dl_bind_ack_t) + 8;

    qreply(q, ctl_blk);
}

static int process_proto(queue_t *q, mblk_t *blk)
{
    union DL_primitives *dlp;

    dlp = (union DL_primitives*)blk->b_rptr;
    switch(dlp->dl_primitive) {
        case DL_BIND_REQ:
            process_dl_bind_req(q, blk);
            break;
        case DL_UNITDATA_REQ:
            process_unitdata_req(q, blk);
            break;
        case DL_INFO_REQ:
            process_info_req(q, blk);
            break;
        case DL_DETACH_REQ:
        case DL_UNBIND_REQ:
        {
            mblk_t *ctrl_blk;
            dl_ok_ack_t *dlp_ack;
            struct ne2k_handle *handle;

            ctrl_blk = allocb(sizeof(dl_ok_ack_t) + 8, BPRI_MED);

            handle = (struct ne2k_handle*)q->q_ptr;
            handle->state = DL_UNBOUND;
            handle->sap = 0;
            if(!ctrl_blk) {
                cmn_err(CE_WARN, "!ne2k: Couldn't allocate buffer for control packet");
                break;
            }
            dlp_ack = (dl_ok_ack_t*)ctrl_blk->b_rptr;
            bzero(dlp_ack, sizeof(dl_ok_ack_t));
            ctrl_blk->b_datap->db_type = M_PCPROTO;
            dlp_ack->dl_primitive = DL_OK_ACK;
            dlp_ack->dl_correct_primitive = dlp->dl_primitive;
            ctrl_blk->b_wptr += sizeof(dl_ok_ack_t);
            qreply(q, ctrl_blk);
            break;
        }
        default:
            cmn_err(CE_WARN, "!ne2k: Unknown code %d asked", dlp->dl_primitive);
    }
}

static
int process_ioctl(queue_t *q, mblk_t *blk)
{
    struct iocblk *iocp;
    struct ne2k_handle *handle;

    handle = (struct ne2k_handle*)q->q_ptr;
    iocp = (struct iocblk*)blk->b_rptr;

    switch(iocp->ioc_cmd) {
        default:
            cmn_err(CE_WARN, "!ne2k: Unknown ioctl 0x%x", iocp->ioc_cmd);
            blk->b_datap->db_type = M_IOCNAK;
            qreply(q, blk);
    }
    return 0;
}

int queuewsrv(queue_t *q)
{
    register struct ne2k_device *dev;
    mblk_t *blk;
    int ret;

    while((blk = getq(q)) != NULL) {
        switch(blk->b_datap->db_type) {
            case M_PROTO:
            case M_PCPROTO:
                process_proto(q, blk);
                break;
            case M_IOCTL:
                process_ioctl(q, blk);
                /* IOCTL responses use the query message buffer, so don't free it */
                continue;
            default:
                cmn_err(CE_WARN, "!ne2k: Unknown message %d", blk->b_datap->db_type);
                break;
        }
        freemsg(blk);
    }
    return 0;
}

queuewput(q, mp)
queue_t *q;
mblk_t *mp;
{
    switch(mp->b_datap->db_type) {
        case M_IOCTL:
        case M_PROTO:
        case M_PCPROTO:
            /* Enqueue IOCTL and PROTO messages to be processed by write 
             * service queue */
            putq(q, mp);
            break;
        case M_FLUSH:
            if(*mp->b_rptr & FLUSHW) {
                flushq(q, FLUSHDATA);
                *mp->b_rptr &= ~FLUSHW;
            }
            if(*mp->b_rptr & FLUSHR) {
                flushq(RD(q), FLUSHDATA);
                qreply(q, mp);
            }
            else {
                freemsg(mp);
            }
            break;
        default:
            cmn_err(CE_WARN, "!ne2k: Unknown message %d", mp->b_datap->db_type);
            break;
    }
}
