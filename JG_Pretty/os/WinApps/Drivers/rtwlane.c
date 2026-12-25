/*
 * rtwlane.c - Realtek RTL8821CE (노트북 내장 무선랜, PCI Express) 드라이버
 *
 * 칩을 다루는 부분은 rtw88 폴더에 있는 Linux의 rtw88 드라이버이고, 이 파일은 그 위와 아래를 잇는다.
 *   아래: Windows WDM 방식의 시작과 제거 -> rtw_pci_probe(), rtw_pci_remove()
 *   위  : JG OS 커널의 무선랜 인터페이스(JgWlan...) -> rtw_ops. Linux에서는 mac80211이 하던 일이며,
 *         함수를 부르는 순서도 mac80211을 따른다.
 * 공유기 검색, 인증, WPA2는 wifimgr.exe가 한다. 암호화도 거기서 하므로 칩에는 키를 넣지 않는다.
 *
 * 카드는 한 장만 지원한다 (rtw88 쪽 호환 계층의 작업 스레드와 인터럽트가 하나뿐이다).
 */

#include "rtw88/compat/jglinux_os.h"

extern struct pci_driver* const jg_pci_driver;

typedef struct
{
    DEVICE_OBJECT          *self, *pdo, *lower;
    struct pci_dev          pci;
    struct pci_dev          bridge;
    struct ieee80211_hw*    hw;             /* rtw_pci_probe()가 성공했다 */
    PVOID                   adapter;        /* JgWlanRegisterAdapter() */
    BOOLEAN                 linuxStarted;
} CARD;

/* mac80211이 만들던 것: 장치 하나, 인터페이스(station) 하나, 연결한 공유기 하나 */
typedef struct
{
    struct ieee80211_hw         hw;         /* 맨 앞 */
    struct wiphy                wiphy;
    const struct ieee80211_ops* ops;
    struct mutex                lock;       /* control() */
    struct ieee80211_vif*       vif;
    struct ieee80211_sta*       sta;
    volatile bool               started, associated, scanning;
    PVOID volatile              adapter;
    u8                          bssid[ ETH_ALEN ];
    u32                         restarts;
} WLAN;

static CARD* gs_card;
static WLAN* gs_wlan;

/* ---------------------------------------------------------------------------
 * rtw88이 부르는 mac80211 함수
 * ------------------------------------------------------------------------- */
struct ieee80211_hw* ieee80211_alloc_hw( size_t privSize, const struct ieee80211_ops* ops )
{
    WLAN* w = kzalloc( sizeof( WLAN ) + 16 + privSize, GFP_KERNEL );
    if( !w ) return NULL;
    w->ops = ops;
    w->hw.wiphy = &w->wiphy;
    w->hw.priv = ( void* )( ( ( ULONG_PTR )( w + 1 ) + 15 ) & ~15ULL );
    w->wiphy.hw = &w->hw;
    w->wiphy.rts_threshold = ~0U;
    mutex_init( &w->lock );
    gs_wlan = w;
    return &w->hw;
}

void ieee80211_free_hw( struct ieee80211_hw* hw )
{
    int i;
    gs_wlan = NULL;
    for( i = 0 ; i < NUM_NL80211_BANDS ; i++ ) kfree( hw->wiphy->bands[ i ] );
    kfree( hw );
}

int ieee80211_register_hw( struct ieee80211_hw* hw )
{
    /* mac80211은 처음에 첫 번째 채널로 맞추어 둔다 */
    hw->conf.chandef.chan = &hw->wiphy->bands[ NL80211_BAND_2GHZ ]->channels[ 0 ];
    hw->conf.chandef.width = NL80211_CHAN_WIDTH_20_NOHT;
    hw->conf.chandef.center_freq1 = hw->conf.chandef.chan->center_freq;
    return 0;
}

void ieee80211_unregister_hw( struct ieee80211_hw* hw ) { ( void )hw; }

void ieee80211_iterate_active_interfaces_atomic( struct ieee80211_hw* hw, u32 flags,
        void ( *iterator )( void* data, u8* mac, struct ieee80211_vif* vif ), void* data )
{
    struct ieee80211_vif* vif = ( ( WLAN* )hw )->vif;
    if( vif ) iterator( data, vif->addr, vif );
}

void ieee80211_iterate_stations_atomic( struct ieee80211_hw* hw, void ( *iterator )( void* data, struct ieee80211_sta* sta ), void* data )
{
    struct ieee80211_sta* sta = ( ( WLAN* )hw )->sta;
    if( sta ) iterator( data, sta );
}

struct ieee80211_sta* ieee80211_find_sta_by_ifaddr( struct ieee80211_hw* hw, const u8* addr, const u8* localAddr )
{
    struct ieee80211_sta* sta = gs_wlan ? gs_wlan->sta : NULL;
    return sta && ether_addr_equal( sta->addr, addr ) ? sta : NULL;
}

/* 받은 프레임. DPC에서 불린다. FCS 4바이트가 붙어 있다 */
void ieee80211_rx_napi( struct ieee80211_hw* hw, struct ieee80211_sta* sta, struct sk_buff* skb, struct napi_struct* napi )
{
    struct ieee80211_rx_status* status = IEEE80211_SKB_RXCB( skb );
    PVOID adapter = ( ( WLAN* )hw )->adapter;
    if( adapter && !( status->flag & RX_FLAG_FAILED_FCS_CRC ) && skb->len > 10 + FCS_LEN )
        JgWlanIndicateReceive( adapter, skb->data, skb->len - FCS_LEN, status->signal );
    kfree_skb( skb );
}

void ieee80211_connection_loss( struct ieee80211_vif* vif ) { DbgPrint( "the access point does not answer" ); }

/* 펌웨어가 멈추었다. 칩을 다시 켜야 한다: wifimgr.exe가 다시 시작하도록 꺼진 것으로 표시한다 */
void ieee80211_restart_hw( struct ieee80211_hw* hw )
{
    ( ( WLAN* )hw )->restarts++;
    ( ( WLAN* )hw )->started = false;
    DbgPrint( "the Wi-Fi firmware stopped working" );
}

/* 절전 중에 펌웨어가 대신 보내는 프레임들 */
static struct sk_buff* new_frame( struct ieee80211_hw* hw, unsigned int length )
{
    struct sk_buff* skb = alloc_skb( hw->extra_tx_headroom + length, GFP_KERNEL );
    if( skb ) skb_reserve( skb, ( int )hw->extra_tx_headroom );
    return skb;
}

struct sk_buff* ieee80211_pspoll_get( struct ieee80211_hw* hw, struct ieee80211_vif* vif )
{
    struct sk_buff* skb = new_frame( hw, sizeof( struct ieee80211_pspoll ) );
    if( !skb ) return NULL;
    struct ieee80211_pspoll* p = skb_put_zero( skb, sizeof( *p ) );
    p->frame_control = IEEE80211_FTYPE_CTL | IEEE80211_STYPE_PSPOLL;
    p->aid = ( u16 )( vif->cfg.aid | 0xC000 );
    ether_addr_copy( p->bssid, vif->bss_conf.bssid );
    ether_addr_copy( p->ta, vif->addr );
    return skb;
}

struct sk_buff* ieee80211_nullfunc_get( struct ieee80211_hw* hw, struct ieee80211_vif* vif, int link, bool qos )
{
    unsigned int length = sizeof( struct ieee80211_hdr_3addr ) + ( qos ? 2 : 0 );
    struct sk_buff* skb = new_frame( hw, length );
    if( !skb ) return NULL;
    struct ieee80211_hdr_3addr* h = skb_put_zero( skb, length );
    h->frame_control = ( u16 )( IEEE80211_FTYPE_DATA | ( qos ? IEEE80211_STYPE_QOS_NULLFUNC : IEEE80211_STYPE_NULLFUNC ) | IEEE80211_FCTL_TODS );
    if( qos ) *( u16* )( h + 1 ) = 7;                       /* 우선순위 7 */
    ether_addr_copy( h->addr1, vif->bss_conf.bssid );
    ether_addr_copy( h->addr2, vif->addr );
    ether_addr_copy( h->addr3, vif->bss_conf.bssid );
    return skb;
}

struct sk_buff* ieee80211_probereq_get( struct ieee80211_hw* hw, const u8* src, const u8* ssid, size_t ssidLen, size_t tailroom )
{
    struct sk_buff* skb = new_frame( hw, ( unsigned int )( sizeof( struct ieee80211_hdr_3addr ) + 2 + ssidLen + tailroom ) );
    if( !skb ) return NULL;
    struct ieee80211_hdr_3addr* h = skb_put_zero( skb, sizeof( *h ) );
    h->frame_control = IEEE80211_FTYPE_MGMT | IEEE80211_STYPE_PROBE_REQ;
    eth_broadcast_addr( h->addr1 );
    ether_addr_copy( h->addr2, src );
    eth_broadcast_addr( h->addr3 );
    u8* ie = skb_put_zero( skb, ( unsigned int )( 2 + ssidLen ) );
    ie[ 1 ] = ( u8 )ssidLen;
    if( ssidLen ) memcpy( ie + 2, ssid, ssidLen );
    return skb;
}

/* 펌웨어는 드라이버 파일 안에 있다 */
__asm__( ".section .rdata,\"dr\"\n"
         ".balign 16\n"
         "gs_firmware: .incbin \"rtw88/rtw8821c_fw.bin\"\n"
         "gs_firmwareEnd: .byte 0\n"
         ".text\n" );
extern const u8 gs_firmware[] __asm__( "gs_firmware" ), gs_firmwareEnd[] __asm__( "gs_firmwareEnd" );

int request_firmware_nowait( void* module, bool uevent, const char* name, struct device* dev, gfp_t flags, void* context,
                             void ( *callback )( const struct firmware* firmware, void* context ) )
{
    static struct firmware firmware;
    firmware.data = gs_firmware;
    firmware.size = ( size_t )( gs_firmwareEnd - gs_firmware );
    callback( &firmware, context );
    return 0;
}

void release_firmware( const struct firmware* firmware ) { ( void )firmware; }

/* ---------------------------------------------------------------------------
 * PCI 설정 공간
 * ------------------------------------------------------------------------- */
static void pci_config( CARD* card, u32 offset, void* data, u32 length, BOOLEAN write )
{
    ULONG bus = 0, address = 0, n;
    IoGetDeviceProperty( card->pdo, DevicePropertyBusNumber, sizeof( bus ), &bus, &n );
    IoGetDeviceProperty( card->pdo, DevicePropertyAddress, sizeof( address ), &address, &n );
    ( write ? HalSetBusDataByOffset : HalGetBusDataByOffset )( PCIConfiguration, bus, ( address >> 16 ) | ( address & 7 ) << 5, data, offset, length );
}

int pcie_capability_read_word( struct pci_dev* dev, int where, u16* value )
{
    *value = 0;
    if( !dev->pcieCap ) return -EINVAL;
    pci_config( gs_card, ( u32 )( dev->pcieCap + where ), value, 2, FALSE );
    return 0;
}

int pcie_capability_set_word( struct pci_dev* dev, int where, u16 bits )
{
    u16 value;
    if( pcie_capability_read_word( dev, where, &value ) ) return -EINVAL;
    value |= bits;
    pci_config( gs_card, ( u32 )( dev->pcieCap + where ), &value, 2, TRUE );
    return 0;
}

static void read_pci( CARD* card )
{
    u16 id[ 2 ];
    u8 where, header[ 2 ];
    ULONG bus = 0, n, slot;
    int left = 48;
    pci_config( card, 0, id, 4, FALSE );
    card->pci.vendor = id[ 0 ];
    card->pci.device = id[ 1 ];
    pci_config( card, 8, &card->pci.revision, 1, FALSE );
    pci_config( card, 0x34, &where, 1, FALSE );
    while( where >= 0x40 && left-- )
    {
        pci_config( card, where, header, 2, FALSE );
        if( header[ 0 ] == 0x10 ) card->pci.pcieCap = where;
        where = header[ 1 ];
    }
    /* 위쪽 브리지의 제조사: Intel이면 받는 동안 ASPM을 끈다 */
    IoGetDeviceProperty( card->pdo, DevicePropertyBusNumber, sizeof( bus ), &bus, &n );
    for( slot = 0 ; bus && slot < 256 ; slot++ )
    {
        u8 type = 0, secondary = 0;
        if( HalGetBusDataByOffset( PCIConfiguration, 0, slot, id, 0, 4 ) != 4 || id[ 0 ] == 0xFFFF ) continue;
        HalGetBusDataByOffset( PCIConfiguration, 0, slot, &type, 0x0E, 1 );
        HalGetBusDataByOffset( PCIConfiguration, 0, slot, &secondary, 0x19, 1 );
        if( ( type & 0x7F ) != 1 || secondary != bus ) continue;
        card->bridge.vendor = id[ 0 ];
        card->pci.bridge = &card->bridge;
        break;
    }
}

/* ---------------------------------------------------------------------------
 * 켜기, 채널, 연결: mac80211과 같은 순서로 rtw_ops를 부른다
 * ------------------------------------------------------------------------- */
static void set_filter( WLAN* w, unsigned int changed, unsigned int flags )
{
    w->ops->configure_filter( &w->hw, changed, &flags, 0 );
}

static NTSTATUS wlan_leave( WLAN* w )
{
    static const u8 none[ ETH_ALEN ];
    if( w->associated )
    {
        struct ieee80211_sta* sta = w->sta;
        w->associated = false;
        w->ops->flush( &w->hw, w->vif, 15, false );
        w->ops->sta_remove( &w->hw, w->vif, sta );
        w->sta = NULL;
        synchronize_irq( 0 );                               /* 받는 쪽이 아직 쓰고 있을 수 있다 */
        kfree( sta );
        w->vif->cfg.assoc = false;
        w->vif->cfg.aid = 0;
        w->ops->bss_info_changed( &w->hw, w->vif, &w->vif->bss_conf, BSS_CHANGED_ASSOC );
    }
    if( !is_zero_ether_addr( w->bssid ) )
    {
        ether_addr_copy( w->bssid, none );
        w->ops->bss_info_changed( &w->hw, w->vif, &w->vif->bss_conf, BSS_CHANGED_BSSID );
    }
    return STATUS_SUCCESS;
}

static void scan_end( WLAN* w )
{
    if( !w->scanning ) return;
    w->scanning = false;
    set_filter( w, FIF_BCN_PRBRESP_PROMISC, 0 );
    w->ops->sw_scan_complete( &w->hw, w->vif );
}

static void wlan_stop( WLAN* w )
{
    if( !w->vif ) return;
    w->started = false;
    scan_end( w );
    wlan_leave( w );
    w->ops->remove_interface( &w->hw, w->vif );
    w->ops->stop( &w->hw );
    synchronize_irq( 0 );
    kfree( w->vif );
    w->vif = NULL;
}

static NTSTATUS wlan_start( WLAN* w )
{
    /* 802.11의 기본 경쟁 창 (WMM 매개변수) */
    static const struct ieee80211_tx_queue_params wmm[ IEEE80211_NUM_ACS ] =
    {
        [ IEEE80211_AC_VO ] = { 47, 3, 7, 2 },   [ IEEE80211_AC_VI ] = { 94, 7, 15, 2 },
        [ IEEE80211_AC_BE ] = { 0, 15, 1023, 3 }, [ IEEE80211_AC_BK ] = { 0, 15, 1023, 7 },
    };
    u16 ac;
    int error;
    if( w->started ) return STATUS_SUCCESS;
    wlan_stop( w );                                         /* 펌웨어가 멈추었던 경우 */
    error = w->ops->start( &w->hw );
    if( error )
    {
        DbgPrint( "the Wi-Fi chip cannot be started (%d)", error );
        return STATUS_IO_DEVICE_ERROR;
    }
    w->vif = kzalloc( sizeof( struct ieee80211_vif ) + ( size_t )w->hw.vif_data_size, GFP_KERNEL );
    if( !w->vif )
    {
        w->ops->stop( &w->hw );
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    eth_zero_addr( w->bssid );
    w->vif->type = NL80211_IFTYPE_STATION;
    w->vif->bss_conf.bssid = w->bssid;
    w->vif->bss_conf.use_short_slot = true;
    w->vif->bss_conf.beacon_int = 100;
    ether_addr_copy( w->vif->addr, w->hw.perm_addr );
    w->ops->add_interface( &w->hw, w->vif );
    w->ops->config( &w->hw, IEEE80211_CONF_CHANGE_CHANNEL );
    set_filter( w, 0, 0 );
    for( ac = 0 ; ac < IEEE80211_NUM_ACS ; ac++ ) w->ops->conf_tx( &w->hw, w->vif, 0, ac, &wmm[ ac ] );
    w->ops->bss_info_changed( &w->hw, w->vif, &w->vif->bss_conf, BSS_CHANGED_ERP_SLOT );
    w->started = true;
    return STATUS_SUCCESS;
}

static NTSTATUS wlan_channel( WLAN* w, u8 number )
{
    int band, i;
    for( band = NL80211_BAND_2GHZ ; band <= NL80211_BAND_5GHZ ; band++ )
    {
        struct ieee80211_supported_band* sband = w->wiphy.bands[ band ];
        for( i = 0 ; sband && i < sband->n_channels ; i++ )
        {
            if( sband->channels[ i ].hw_value != number ) continue;
            w->hw.conf.chandef.chan = &sband->channels[ i ];
            w->hw.conf.chandef.center_freq1 = sband->channels[ i ].center_freq;
            w->hw.conf.chandef.width = NL80211_CHAN_WIDTH_20;
            return w->ops->config( &w->hw, IEEE80211_CONF_CHANGE_CHANNEL ) ? STATUS_IO_DEVICE_ERROR : STATUS_SUCCESS;
        }
    }
    return STATUS_INVALID_PARAMETER;
}

static NTSTATUS wlan_join( WLAN* w, const JG_WLAN_REQUEST* r )
{
    struct ieee80211_prep_tx_info info = { 0 };
    scan_end( w );
    wlan_leave( w );
    ether_addr_copy( w->bssid, r->Bssid );
    w->vif->bss_conf.beacon_int = r->BeaconInterval ? r->BeaconInterval : 100;
    w->ops->bss_info_changed( &w->hw, w->vif, &w->vif->bss_conf, BSS_CHANGED_BSSID | BSS_CHANGED_BEACON_INT );
    w->ops->mgd_prepare_tx( &w->hw, w->vif, &info );
    return STATUS_SUCCESS;
}

static NTSTATUS wlan_associated( WLAN* w, const JG_WLAN_REQUEST* r )
{
    struct ieee80211_sta* sta;
    int i;
    if( w->associated ) return STATUS_SUCCESS;
    if( is_zero_ether_addr( w->bssid ) ) return STATUS_INVALID_DEVICE_REQUEST;
    sta = kzalloc( sizeof( *sta ) + ( size_t )w->hw.sta_data_size, GFP_KERNEL );
    if( !sta ) return STATUS_INSUFFICIENT_RESOURCES;
    ether_addr_copy( sta->addr, w->bssid );
    sta->deflink.supp_rates[ NL80211_BAND_2GHZ ] = 0xFFF;   /* 1~11M, 6~54M */
    sta->deflink.supp_rates[ NL80211_BAND_5GHZ ] = 0xFF;    /* 6~54M */
    sta->deflink.bandwidth = IEEE80211_STA_RX_BW_20;
    if( r->HtSupported )
    {
        struct ieee80211_sta_ht_cap* ht = &sta->deflink.ht_cap;
        ht->ht_supported = true;
        ht->cap = r->HtCapability;
        ht->ampdu_factor = IEEE80211_HT_MAX_AMPDU_64K;
        for( i = 0 ; i < 4 ; i++ ) ht->mcs.rx_mask[ i ] = r->HtMcs[ i ];
    }
    if( w->ops->sta_add( &w->hw, w->vif, sta ) )
    {
        kfree( sta );
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    w->sta = sta;
    w->vif->cfg.assoc = true;
    w->vif->cfg.aid = r->Aid;
    w->vif->bss_conf.dtim_period = r->DtimPeriod ? r->DtimPeriod : 1;
    w->vif->bss_conf.use_short_slot = w->hw.conf.chandef.chan->band == NL80211_BAND_5GHZ || ( r->Capability & 0x0400 );
    w->ops->bss_info_changed( &w->hw, w->vif, &w->vif->bss_conf, BSS_CHANGED_ASSOC | BSS_CHANGED_ERP_SLOT );
    w->associated = true;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI wlan_control( PVOID context, const JG_WLAN_REQUEST* r )
{
    WLAN* w = ( WLAN* )context;
    NTSTATUS status = STATUS_SUCCESS;
    mutex_lock( &w->lock );
    if( r->Code == JG_WLAN_START ) status = wlan_start( w );
    else if( r->Code == JG_WLAN_STOP ) wlan_stop( w );
    else if( !w->started ) status = STATUS_DEVICE_NOT_CONNECTED;
    else switch( r->Code )
    {
    case JG_WLAN_SCAN_BEGIN:
        if( w->scanning ) break;
        wlan_leave( w );
        w->ops->sw_scan_start( &w->hw, w->vif, w->vif->addr );
        set_filter( w, FIF_BCN_PRBRESP_PROMISC, FIF_BCN_PRBRESP_PROMISC );
        w->scanning = true;
        break;
    case JG_WLAN_SCAN_END:    scan_end( w ); break;
    case JG_WLAN_SET_CHANNEL: status = wlan_channel( w, r->Channel ); break;
    case JG_WLAN_JOIN:        status = wlan_join( w, r ); break;
    case JG_WLAN_ASSOCIATED:  status = wlan_associated( w, r ); break;
    case JG_WLAN_LEAVE:       status = wlan_leave( w ); break;
    default:                  status = STATUS_NOT_SUPPORTED;
    }
    mutex_unlock( &w->lock );
    return status;
}

static BOOLEAN NTAPI wlan_send( PVOID context, const void* frame, ULONG length )
{
    WLAN* w = ( WLAN* )context;
    struct ieee80211_tx_control control = { NULL };
    struct sk_buff* skb;
    u16 type;
    if( !w->started || length < sizeof( struct ieee80211_hdr_3addr ) || length > IEEE80211_MAX_DATA_LEN + 100 ) return FALSE;
    skb = new_frame( &w->hw, length );
    if( !skb ) return FALSE;
    skb_put_data( skb, frame, length );
    type = ( ( struct ieee80211_hdr* )skb->data )->frame_control;
    /* 관리 프레임과 우선순위 없는 데이터. priority는 칩의 큐 번호(TID)이다 */
    skb->queueMapping = ieee80211_is_data( type ) ? IEEE80211_AC_BE : IEEE80211_AC_VO;
    IEEE80211_SKB_CB( skb )->control.vif = w->vif;
    if( ieee80211_is_data( type ) ) control.sta = w->sta;
    w->ops->tx( &w->hw, &control, skb );
    return TRUE;
}

/* ---------------------------------------------------------------------------
 * 장치의 시작과 제거
 * ------------------------------------------------------------------------- */
static void card_stop( CARD* card )
{
    WLAN* w = gs_wlan;
    if( card->adapter ) JgWlanUnregisterAdapter( card->adapter );    /* 이제 wlan_control, wlan_send가 불리지 않는다 */
    if( w ) w->adapter = NULL;
    card->adapter = NULL;
    if( card->hw )
    {
        wlan_stop( w );
        jg_pci_driver->remove( &card->pci );
    }
    card->hw = NULL;
    if( card->linuxStarted ) jg_linux_stop();
    card->linuxStarted = FALSE;
    if( gs_card == card ) gs_card = NULL;
}

static NTSTATUS card_start( CARD* card, const CM_RESOURCE_LIST* list )
{
    JG_WLAN_ADAPTER adapter;
    const struct pci_device_id* id;
    ULONG i;
    int error;
    NTSTATUS status;
    if( gs_card ) return STATUS_NOT_SUPPORTED;
    gs_card = card;
    memset( &card->pci, 0, sizeof( card->pci ) );
    card->pci.irq = -1;
    card->pci.lower = card->lower;
    for( i = 0 ; list && i < list->PartialCount ; i++ )
    {
        const CM_PARTIAL_RESOURCE_DESCRIPTOR* r = &list->Partial[ i ];
        if( r->Type == CmResourceTypeMemory && !card->pci.registers )
        {
            card->pci.registers = MmMapIoSpace( r->u.Memory.Start, r->u.Memory.Length, MmNonCached );
            card->pci.registerSize = r->u.Memory.Length;
        }
        else if( r->Type == CmResourceTypeInterrupt ) card->pci.irq = ( int )r->u.Interrupt.Vector;
    }
    status = STATUS_DEVICE_CONFIGURATION_ERROR;
    if( !card->pci.registers ) goto fail;
    read_pci( card );
    for( id = jg_pci_driver->id_table ; id->vendor && ( id->vendor != card->pci.vendor || id->device != card->pci.device ) ; id++ ) {}
    if( !id->vendor )
    {
        DbgPrint( "PCI %04X:%04X is not supported", card->pci.vendor, card->pci.device );
        status = STATUS_NOT_SUPPORTED;
        goto fail;
    }
    status = jg_linux_start();
    if( !NT_SUCCESS( status ) ) goto fail;
    card->linuxStarted = TRUE;
    error = jg_pci_driver->probe( &card->pci, id );
    if( error )
    {
        DbgPrint( "the Wi-Fi chip did not answer (%d)", error );
        status = STATUS_IO_DEVICE_ERROR;
        goto fail;
    }
    card->hw = pci_get_drvdata( &card->pci );
    memset( &adapter, 0, sizeof( adapter ) );
    adapter.Size = sizeof( adapter );
    ether_addr_copy( adapter.Mac, card->hw->perm_addr );
    adapter.Bands = 3;
    adapter.Streams = 1;
    adapter.Name = "RTL8821CE";
    adapter.Context = card->hw;
    adapter.Control = wlan_control;
    adapter.Send = wlan_send;
    card->adapter = JgWlanRegisterAdapter( &adapter );
    gs_wlan->adapter = card->adapter;
    status = STATUS_INSUFFICIENT_RESOURCES;
    if( !card->adapter ) goto fail;
    return STATUS_SUCCESS;
fail:
    card_stop( card );
    return status;
}

static NTSTATUS NTAPI card_started( DEVICE_OBJECT* device, IRP* irp, PVOID event )
{
    KeSetEvent( ( KEVENT* )event, 0, FALSE );
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS NTAPI pass_down( DEVICE_OBJECT* device, IRP* irp )
{
    IoSkipCurrentIrpStackLocation( irp );
    return IoCallDriver( ( ( CARD* )device->DeviceExtension )->lower, irp );
}

static NTSTATUS NTAPI plug_and_play( DEVICE_OBJECT* device, IRP* irp )
{
    CARD* card = ( CARD* )device->DeviceExtension;
    IO_STACK_LOCATION* s = IoGetCurrentIrpStackLocation( irp );
    KEVENT event;
    NTSTATUS status;
    switch( s->MinorFunction )
    {
    case IRP_MN_START_DEVICE:                               /* 아래의 버스 드라이버가 먼저 장치를 켠다 */
        KeInitializeEvent( &event, NotificationEvent, FALSE );
        IoCopyCurrentIrpStackLocationToNext( irp );
        IoSetCompletionRoutine( irp, card_started, &event, TRUE, TRUE, TRUE );
        if( IoCallDriver( card->lower, irp ) == STATUS_PENDING ) KeWaitForSingleObject( &event, Executive, KernelMode, FALSE, NULL );
        status = irp->IoStatus.u.Status;
        if( NT_SUCCESS( status ) ) status = card_start( card, s->Parameters.StartDevice.AllocatedResourcesTranslated );
        irp->IoStatus.u.Status = status;
        IoCompleteRequest( irp, 0 );
        return status;
    case IRP_MN_SURPRISE_REMOVAL:
    case IRP_MN_STOP_DEVICE:
        card_stop( card );
        irp->IoStatus.u.Status = STATUS_SUCCESS;
        break;
    case IRP_MN_REMOVE_DEVICE:
        card_stop( card );
        irp->IoStatus.u.Status = STATUS_SUCCESS;
        status = pass_down( device, irp );
        IoDetachDevice( card->lower );
        IoDeleteDevice( device );
        return status;
    case IRP_MN_QUERY_REMOVE_DEVICE:
    case IRP_MN_QUERY_STOP_DEVICE:
        irp->IoStatus.u.Status = STATUS_SUCCESS;
        break;
    }
    return pass_down( device, irp );
}

static NTSTATUS NTAPI add_device( DRIVER_OBJECT* driver, DEVICE_OBJECT* pdo )
{
    DEVICE_OBJECT* device;
    NTSTATUS status = IoCreateDevice( driver, sizeof( CARD ), NULL, FILE_DEVICE_NETWORK, 0, FALSE, &device );
    if( !NT_SUCCESS( status ) ) return status;
    CARD* card = ( CARD* )device->DeviceExtension;          /* 0으로 채워져 있다 */
    card->self = device;
    card->pdo = pdo;
    card->lower = IoAttachDeviceToDeviceStack( device, pdo );
    if( !card->lower )
    {
        IoDeleteDevice( device );
        return STATUS_NO_SUCH_DEVICE;
    }
    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static void NTAPI unload( DRIVER_OBJECT* driver ) {}

NTSTATUS NTAPI DriverEntry( DRIVER_OBJECT* driver, UNICODE_STRING* registryPath )
{
    driver->DriverExtension->AddDevice = add_device;
    driver->DriverUnload = unload;
    driver->MajorFunction[ IRP_MJ_PNP ] = plug_and_play;
    driver->MajorFunction[ IRP_MJ_POWER ] = pass_down;
    driver->MajorFunction[ IRP_MJ_SYSTEM_CONTROL ] = pass_down;
    return STATUS_SUCCESS;
}
