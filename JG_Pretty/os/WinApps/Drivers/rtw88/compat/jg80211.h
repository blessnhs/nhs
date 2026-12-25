/*
 * jg80211.h - rtw88이 쓰는 802.11 형식과 mac80211 구조체
 *
 * 프레임 형식과 능력 비트는 IEEE 802.11 표준의 값이다. mac80211 구조체는 rtw88이 읽고 쓰는 항목만 있다.
 * 실제 일은 ../rtwlane.c가 한다 (mac80211이 하던 순서대로 rtw_ops를 부른다).
 */
#ifndef JG80211_H
#define JG80211_H

/* ---------------------------------------------------------------------------
 * 프레임
 * ------------------------------------------------------------------------- */
#define FCS_LEN                         4
#define IEEE80211_FCTL_FTYPE            0x000C
#define IEEE80211_FCTL_STYPE            0x00F0
#define IEEE80211_FCTL_TODS             0x0100
#define IEEE80211_FCTL_FROMDS           0x0200
#define IEEE80211_FTYPE_MGMT            0x0000
#define IEEE80211_FTYPE_CTL             0x0004
#define IEEE80211_FTYPE_DATA            0x0008
#define IEEE80211_STYPE_PROBE_REQ       0x0040
#define IEEE80211_STYPE_BEACON          0x0080
#define IEEE80211_STYPE_NULLFUNC        0x0040
#define IEEE80211_STYPE_QOS_NULLFUNC    0x00C0
#define IEEE80211_STYPE_PSPOLL          0x00A0
#define IEEE80211_SCTL_SEQ              0xFFF0
#define IEEE80211_MAX_SSID_LEN          32
#define IEEE80211_MAX_DATA_LEN          2304
#define IEEE80211_NUM_TIDS              16

struct ieee80211_hdr
{
    __le16  frame_control, duration_id;
    u8      addr1[ ETH_ALEN ], addr2[ ETH_ALEN ], addr3[ ETH_ALEN ];
    __le16  seq_ctrl;
    u8      addr4[ ETH_ALEN ];
} __packed __aligned( 2 );
struct ieee80211_hdr_3addr
{
    __le16  frame_control, duration_id;
    u8      addr1[ ETH_ALEN ], addr2[ ETH_ALEN ], addr3[ ETH_ALEN ];
    __le16  seq_ctrl;
} __packed __aligned( 2 );
struct ieee80211_pspoll { __le16 frame_control, aid; u8 bssid[ ETH_ALEN ], ta[ ETH_ALEN ]; } __packed __aligned( 2 );

#define JG_FRAME_IS( name, mask, value ) static inline bool ieee80211_is_##name( __le16 fc ) { return ( fc & ( mask ) ) == ( value ); }
JG_FRAME_IS( mgmt,         IEEE80211_FCTL_FTYPE, IEEE80211_FTYPE_MGMT )
JG_FRAME_IS( ctl,          IEEE80211_FCTL_FTYPE, IEEE80211_FTYPE_CTL )
JG_FRAME_IS( data,         IEEE80211_FCTL_FTYPE, IEEE80211_FTYPE_DATA )
JG_FRAME_IS( beacon,       IEEE80211_FCTL_FTYPE | IEEE80211_FCTL_STYPE, IEEE80211_FTYPE_MGMT | IEEE80211_STYPE_BEACON )
/* NULLFUNC과 QOS_NULLFUNC은 QoS 비트만 다르다 */
JG_FRAME_IS( any_nullfunc, IEEE80211_FCTL_FTYPE | ( IEEE80211_FCTL_STYPE & ~0x80 ), IEEE80211_FTYPE_DATA | IEEE80211_STYPE_NULLFUNC )
#define ieee80211_has_tods( fc )        ( ( ( fc ) & IEEE80211_FCTL_TODS ) != 0 )
#define ieee80211_has_fromds( fc )      ( ( ( fc ) & IEEE80211_FCTL_FROMDS ) != 0 )

#define WLAN_CIPHER_SUITE_WEP40         0x000FAC01
#define WLAN_CIPHER_SUITE_TKIP          0x000FAC02
#define WLAN_CIPHER_SUITE_CCMP          0x000FAC04
#define WLAN_CIPHER_SUITE_WEP104        0x000FAC05
#define WLAN_CIPHER_SUITE_AES_CMAC      0x000FAC06
#define WLAN_CIPHER_SUITE_GCMP          0x000FAC08
#define WLAN_CIPHER_SUITE_GCMP_256      0x000FAC09
#define WLAN_CIPHER_SUITE_CCMP_256      0x000FAC0A
#define WLAN_CIPHER_SUITE_BIP_GMAC_128  0x000FAC0B
#define WLAN_CIPHER_SUITE_BIP_GMAC_256  0x000FAC0C
#define WLAN_CIPHER_SUITE_BIP_CMAC_256  0x000FAC0D

/* 802.11n (HT) */
#define IEEE80211_HT_CAP_LDPC_CODING        0x0001
#define IEEE80211_HT_CAP_SUP_WIDTH_20_40    0x0002
#define IEEE80211_HT_CAP_SGI_20             0x0020
#define IEEE80211_HT_CAP_SGI_40             0x0040
#define IEEE80211_HT_CAP_TX_STBC            0x0080
#define IEEE80211_HT_CAP_RX_STBC            0x0300
#define IEEE80211_HT_CAP_RX_STBC_SHIFT      8
#define IEEE80211_HT_CAP_MAX_AMSDU          0x0800
#define IEEE80211_HT_CAP_DSSSCCK40          0x1000
#define IEEE80211_HT_MAX_AMPDU_64K          3
#define IEEE80211_HT_MPDU_DENSITY_2         4
#define IEEE80211_HT_MPDU_DENSITY_4         5
#define IEEE80211_HT_MPDU_DENSITY_8         6
#define IEEE80211_HT_MPDU_DENSITY_16        7
#define IEEE80211_HT_MCS_TX_DEFINED         0x01
struct ieee80211_mcs_info { u8 rx_mask[ 10 ]; __le16 rx_highest; u8 tx_params, reserved[ 3 ]; } __packed;
struct ieee80211_sta_ht_cap { u16 cap; bool ht_supported; u8 ampdu_factor, ampdu_density; struct ieee80211_mcs_info mcs; };

/* 802.11ac (VHT) */
#define IEEE80211_VHT_CAP_MAX_MPDU_LENGTH_11454             0x00000002
#define IEEE80211_VHT_CAP_RXLDPC                            0x00000010
#define IEEE80211_VHT_CAP_SHORT_GI_80                       0x00000020
#define IEEE80211_VHT_CAP_TXSTBC                            0x00000080
#define IEEE80211_VHT_CAP_RXSTBC_1                          0x00000100
#define IEEE80211_VHT_CAP_RXSTBC_MASK                       0x00000700
#define IEEE80211_VHT_CAP_SU_BEAMFORMER_CAPABLE             0x00000800
#define IEEE80211_VHT_CAP_SU_BEAMFORMEE_CAPABLE             0x00001000
#define IEEE80211_VHT_CAP_BEAMFORMEE_STS_SHIFT              13
#define IEEE80211_VHT_CAP_SOUNDING_DIMENSIONS_SHIFT         16
#define IEEE80211_VHT_CAP_SOUNDING_DIMENSIONS_MASK          ( 7 << IEEE80211_VHT_CAP_SOUNDING_DIMENSIONS_SHIFT )
#define IEEE80211_VHT_CAP_MU_BEAMFORMER_CAPABLE             0x00080000
#define IEEE80211_VHT_CAP_MU_BEAMFORMEE_CAPABLE             0x00100000
#define IEEE80211_VHT_CAP_HTC_VHT                           0x00400000
#define IEEE80211_VHT_CAP_MAX_A_MPDU_LENGTH_EXPONENT_MASK   ( 7 << 23 )
#define IEEE80211_VHT_MCS_SUPPORT_0_7                       0
#define IEEE80211_VHT_MCS_SUPPORT_0_8                       1
#define IEEE80211_VHT_MCS_SUPPORT_0_9                       2
#define IEEE80211_VHT_MCS_NOT_SUPPORTED                     3
struct ieee80211_vht_mcs_info { __le16 rx_mcs_map, rx_highest, tx_mcs_map, tx_highest; } __packed;
struct ieee80211_sta_vht_cap { bool vht_supported; u32 cap; struct ieee80211_vht_mcs_info vht_mcs; };

/* ---------------------------------------------------------------------------
 * 채널과 속도
 * ------------------------------------------------------------------------- */
enum nl80211_band { NL80211_BAND_2GHZ, NL80211_BAND_5GHZ, NL80211_BAND_60GHZ, NUM_NL80211_BANDS };
enum nl80211_chan_width { NL80211_CHAN_WIDTH_20_NOHT, NL80211_CHAN_WIDTH_20, NL80211_CHAN_WIDTH_40, NL80211_CHAN_WIDTH_80 };
enum nl80211_iftype
{
    NL80211_IFTYPE_UNSPECIFIED, NL80211_IFTYPE_ADHOC, NL80211_IFTYPE_STATION, NL80211_IFTYPE_AP, NL80211_IFTYPE_MONITOR,
    NL80211_IFTYPE_MESH_POINT
};

#define IEEE80211_CHAN_NO_IR            0x0002
#define IEEE80211_CHAN_RADAR            0x0008
#define IEEE80211_CHAN_NO_HT40PLUS      0x0010
#define IEEE80211_CHAN_NO_HT40MINUS     0x0020
#define IEEE80211_CHAN_NO_80MHZ         0x0080
struct ieee80211_channel { enum nl80211_band band; u32 center_freq; u16 hw_value; u32 flags; int max_power; };
struct ieee80211_rate { u32 flags; u16 bitrate, hw_value, hw_value_short; };
#define IEEE80211_RATE_SHORT_PREAMBLE   1
struct ieee80211_supported_band
{
    struct ieee80211_channel*       channels;
    struct ieee80211_rate*          bitrates;
    enum nl80211_band               band;
    int                             n_channels, n_bitrates;
    struct ieee80211_sta_ht_cap     ht_cap;
    struct ieee80211_sta_vht_cap    vht_cap;
};
struct cfg80211_chan_def { struct ieee80211_channel* chan; enum nl80211_chan_width width; u32 center_freq1, center_freq2; };
static inline int ieee80211_channel_to_frequency( int channel, enum nl80211_band band )
{
    if( band == NL80211_BAND_2GHZ ) return channel == 14 ? 2484 : 2407 + channel * 5;
    return 5000 + channel * 5;
}

enum rate_info_flags { RATE_INFO_FLAGS_MCS = 1, RATE_INFO_FLAGS_VHT_MCS = 2, RATE_INFO_FLAGS_SHORT_GI = 4 };
enum rate_info_bw { RATE_INFO_BW_20, RATE_INFO_BW_40, RATE_INFO_BW_80 };
struct rate_info { u8 flags, bw; u16 legacy; u8 mcs, nss; };
u32 cfg80211_calculate_bitrate( struct rate_info* rate );       /* 100kbps 단위 */

struct cfg80211_bitrate_mask
{
    struct { u32 legacy; u8 ht_mcs[ 10 ]; u16 vht_mcs[ 8 ]; } control[ NUM_NL80211_BANDS ];
};
#define NL80211_STA_INFO_TX_BITRATE     8
struct station_info { u64 filled; struct rate_info txrate; };

/* ---------------------------------------------------------------------------
 * 규제 지역, 전력 제한, 검색 (rtw88이 이름만 쓰는 것이 많다)
 * ------------------------------------------------------------------------- */
enum nl80211_dfs_regions { NL80211_DFS_UNSET, NL80211_DFS_FCC, NL80211_DFS_ETSI, NL80211_DFS_JP };
enum nl80211_reg_initiator { NL80211_REGDOM_SET_BY_CORE, NL80211_REGDOM_SET_BY_USER, NL80211_REGDOM_SET_BY_DRIVER };
struct regulatory_request { enum nl80211_reg_initiator initiator; char alpha2[ 3 ]; enum nl80211_dfs_regions dfs_region; };
#define REGULATORY_STRICT_REG           0x0002
#define REGULATORY_COUNTRY_IE_IGNORE    0x0040
#define regulatory_hint( wiphy, name )  0

enum nl80211_sar_type { NL80211_SAR_TYPE_POWER };
struct cfg80211_sar_freq_ranges { u32 start_freq, end_freq; };
struct cfg80211_sar_capa { enum nl80211_sar_type type; u32 num_freq_ranges; const struct cfg80211_sar_freq_ranges* freq_ranges; };
struct cfg80211_sar_sub_specs { s32 power; u32 freq_range_index; };
struct cfg80211_sar_specs { enum nl80211_sar_type type; u32 num_sub_specs; struct cfg80211_sar_sub_specs sub_specs[]; };

struct cfg80211_ssid { u8 ssid[ IEEE80211_MAX_SSID_LEN ]; u8 ssid_len; };
#define cfg80211_ssid_eq( a, b )        ( ( a )->ssid_len == ( b )->ssid_len && memcmp( ( a )->ssid, ( b )->ssid, ( a )->ssid_len ) == 0 )
struct cfg80211_match_set { struct cfg80211_ssid ssid; };
struct cfg80211_scan_request
{
    struct cfg80211_ssid*       ssids;
    int                         n_ssids;
    u32                         n_channels;
    size_t                      ie_len;
    u16                         duration;
    bool                        duration_mandatory, no_cck;
    u32                         flags;
    u8                          mac_addr[ ETH_ALEN ], mac_addr_mask[ ETH_ALEN ];
    struct ieee80211_channel**  channels;
};
struct cfg80211_scan_info { bool aborted; };
struct cfg80211_sched_scan_plan { u32 interval, iterations; };
struct cfg80211_wowlan;
struct wiphy_wowlan_support;
#define NL80211_SCAN_FLAG_RANDOM_ADDR   8
#define NL80211_SCAN_FLAG_RANDOM_SN     0x800
struct ieee80211_scan_ies { const u8* ies[ NUM_NL80211_BANDS ]; size_t len[ NUM_NL80211_BANDS ]; const u8* common_ies; size_t common_ie_len; };
struct ieee80211_scan_request { struct ieee80211_scan_ies ies; struct cfg80211_scan_request req; };
static inline void get_random_mask_addr( u8* out, const u8* addr, const u8* mask )
{
    int i;
    eth_random_addr( out );
    for( i = 0 ; i < ETH_ALEN ; i++ ) out[ i ] = ( out[ i ] & ~mask[ i ] ) | ( addr[ i ] & mask[ i ] );
}

/* ---------------------------------------------------------------------------
 * mac80211
 * ------------------------------------------------------------------------- */
struct ieee80211_iface_limit { u16 max, types; };
struct ieee80211_iface_combination { const struct ieee80211_iface_limit* limits; u32 num_different_channels; u16 max_interfaces; u8 n_limits; };
#define WIPHY_FLAG_SUPPORTS_TDLS                1
#define WIPHY_FLAG_TDLS_EXTERNAL_SETUP          2
#define NL80211_FEATURE_SCAN_RANDOM_MAC_ADDR    1
#define wiphy_ext_feature_set( wiphy, feature ) do {} while( 0 )
struct wiphy
{
    u16     interface_modes;
    u32     flags, features, regulatory_flags, rts_threshold;
    int     max_scan_ssids, max_scan_ie_len;
    u32     available_antennas_tx, available_antennas_rx;
    const struct ieee80211_iface_combination* iface_combinations;
    int     n_iface_combinations;
    struct ieee80211_supported_band* bands[ NUM_NL80211_BANDS ];
    const struct cfg80211_sar_capa* sar_capa;
    void    ( *reg_notifier )( struct wiphy* wiphy, struct regulatory_request* request );
    struct ieee80211_hw* hw;
};
#define wiphy_to_ieee80211_hw( w )      ( ( w )->hw )

enum ieee80211_ac_numbers { IEEE80211_AC_VO, IEEE80211_AC_VI, IEEE80211_AC_BE, IEEE80211_AC_BK };
#define IEEE80211_NUM_ACS               4
struct ieee80211_tx_queue_params { u16 txop, cw_min, cw_max; u8 aifs; };

#define IEEE80211_CONF_IDLE             4
#define IEEE80211_CONF_CHANGE_CHANNEL   0x40
#define IEEE80211_CONF_CHANGE_IDLE      0x100
struct ieee80211_conf { u32 flags; struct cfg80211_chan_def chandef; };
struct ieee80211_hw
{
    struct ieee80211_conf   conf;
    struct wiphy*           wiphy;
    void*                   priv;
    unsigned int            extra_tx_headroom;
    int                     sta_data_size, vif_data_size, txq_data_size;
    u16                     queues;
    u8                      perm_addr[ ETH_ALEN ];
};
#define ieee80211_hw_set( hw, flag )    do {} while( 0 )
#define SET_IEEE80211_DEV( hw, dev )    do {} while( 0 )
#define SET_IEEE80211_PERM_ADDR( hw, a ) ether_addr_copy( ( hw )->perm_addr, a )

#define BSS_CHANGED_ASSOC               ( 1ULL << 0 )
#define BSS_CHANGED_ERP_SLOT            ( 1ULL << 3 )
#define BSS_CHANGED_BEACON_INT          ( 1ULL << 6 )
#define BSS_CHANGED_BSSID               ( 1ULL << 7 )
#define BSS_CHANGED_BEACON              ( 1ULL << 8 )
#define BSS_CHANGED_BEACON_ENABLED      ( 1ULL << 9 )
#define BSS_CHANGED_CQM                 ( 1ULL << 10 )
#define BSS_CHANGED_PS                  ( 1ULL << 17 )
#define BSS_CHANGED_MU_GROUPS           ( 1ULL << 23 )
struct ieee80211_bss_conf
{
    const u8*   bssid;
    bool        use_short_slot, enable_beacon;
    u8          dtim_period;
    u16         beacon_int;
    u32         basic_rates;
    s32         cqm_rssi_thold;
    u32         cqm_rssi_hyst;
    struct { u8 membership[ 8 ], position[ 16 ]; } mu_group;
};
#define IEEE80211_VIF_BEACON_FILTER     1
#define IEEE80211_VIF_SUPPORTS_CQM_RSSI 2
struct ieee80211_sta;
struct ieee80211_vif;
struct ieee80211_txq { struct ieee80211_vif* vif; struct ieee80211_sta* sta; u8 tid, ac; u8 drv_priv[] __aligned( 8 ); };
struct ieee80211_vif
{
    enum nl80211_iftype         type;
    struct { bool assoc, ps; u16 aid; u8 ap_addr[ ETH_ALEN ]; } cfg;
    struct ieee80211_bss_conf   bss_conf;
    u8                          addr[ ETH_ALEN ] __aligned( 2 );
    bool                        p2p;
    u32                         driver_flags;
    struct ieee80211_txq*       txq;
    u8                          drv_priv[] __aligned( 8 );
};
#define ieee80211_vif_type_p2p( vif )   ( ( vif )->type )
enum ieee80211_sta_rx_bandwidth { IEEE80211_STA_RX_BW_20, IEEE80211_STA_RX_BW_40, IEEE80211_STA_RX_BW_80 };
struct ieee80211_sta
{
    u8      addr[ ETH_ALEN ] __aligned( 2 );
    struct
    {
        u32                             supp_rates[ NUM_NL80211_BANDS ];
        struct ieee80211_sta_ht_cap     ht_cap;
        struct ieee80211_sta_vht_cap    vht_cap;
        enum ieee80211_sta_rx_bandwidth bandwidth;
        struct { u16 max_rc_amsdu_len; } agg;
    } deflink;
    struct ieee80211_txq*   txq[ IEEE80211_NUM_TIDS + 1 ];
    u8      drv_priv[] __aligned( 8 );
};

enum set_key_cmd { SET_KEY, DISABLE_KEY };
#define IEEE80211_KEY_FLAG_GENERATE_IV      0x02
#define IEEE80211_KEY_FLAG_GENERATE_MMIC    0x04
#define IEEE80211_KEY_FLAG_PAIRWISE         0x08
#define IEEE80211_KEY_FLAG_SW_MGMT_TX       0x10
struct ieee80211_key_conf { u32 cipher; u8 hw_key_idx; s8 keyidx; u16 flags; u8 keylen; u8 key[]; };

#define IEEE80211_TX_CTL_REQ_TX_STATUS          0x0001
#define IEEE80211_TX_CTL_NO_ACK                 0x0004
#define IEEE80211_TX_CTL_AMPDU                  0x0040
#define IEEE80211_TX_STAT_ACK                   0x0200
#define IEEE80211_TX_STAT_NOACK_TRANSMITTED     0x0400
struct ieee80211_tx_info
{
    u32     flags;
    union
    {
        struct { struct ieee80211_vif* vif; struct ieee80211_key_conf* hw_key; bool use_rts; } control;
        struct { void* status_driver_data[ 2 ]; } status;
    };
};
#define IEEE80211_SKB_CB( skb )         ( ( struct ieee80211_tx_info* )( skb )->cb )
#define ieee80211_tx_info_clear_status( info ) do {} while( 0 )
struct ieee80211_tx_control { struct ieee80211_sta* sta; };

#define RX_FLAG_DECRYPTED               2
#define RX_FLAG_MACTIME_START           4
#define RX_FLAG_FAILED_FCS_CRC          0x20
enum mac80211_rx_encoding { RX_ENC_LEGACY, RX_ENC_HT, RX_ENC_VHT };
struct ieee80211_rx_status
{
    u64     mactime;
    u32     flag;
    u16     freq;
    u8      band, encoding, bw, rate_idx, nss, chains;
    s8      signal, chain_signal[ 4 ];
};
#define IEEE80211_SKB_RXCB( skb )       ( ( struct ieee80211_rx_status* )( skb )->cb )

#define FIF_ALLMULTI                    0x02
#define FIF_FCSFAIL                     0x04
#define FIF_BCN_PRBRESP_PROMISC         0x10
#define FIF_OTHER_BSS                   0x40
#define IEEE80211_RC_BW_CHANGED         1
#define IEEE80211_IFACE_ITER_NORMAL     0
enum ieee80211_smps_mode { IEEE80211_SMPS_AUTOMATIC, IEEE80211_SMPS_OFF, IEEE80211_SMPS_STATIC };
enum ieee80211_reconfig_type { IEEE80211_RECONFIG_TYPE_RESTART };
enum nl80211_cqm_rssi_threshold_event { NL80211_CQM_RSSI_THRESHOLD_EVENT_LOW, NL80211_CQM_RSSI_THRESHOLD_EVENT_HIGH };
struct ieee80211_prep_tx_info { u16 duration; };
enum ieee80211_ampdu_mlme_action
{
    IEEE80211_AMPDU_RX_START, IEEE80211_AMPDU_RX_STOP, IEEE80211_AMPDU_TX_START, IEEE80211_AMPDU_TX_STOP_CONT,
    IEEE80211_AMPDU_TX_STOP_FLUSH, IEEE80211_AMPDU_TX_STOP_FLUSH_CONT, IEEE80211_AMPDU_TX_OPERATIONAL
};
#define IEEE80211_AMPDU_TX_START_IMMEDIATE 1
struct ieee80211_ampdu_params { enum ieee80211_ampdu_mlme_action action; struct ieee80211_sta* sta; u16 tid; };

struct ieee80211_ops
{
    void ( *tx )( struct ieee80211_hw*, struct ieee80211_tx_control*, struct sk_buff* );
    void ( *wake_tx_queue )( struct ieee80211_hw*, struct ieee80211_txq* );
    int  ( *start )( struct ieee80211_hw* );
    void ( *stop )( struct ieee80211_hw* );
    int  ( *config )( struct ieee80211_hw*, u32 changed );
    int  ( *add_interface )( struct ieee80211_hw*, struct ieee80211_vif* );
    void ( *remove_interface )( struct ieee80211_hw*, struct ieee80211_vif* );
    int  ( *change_interface )( struct ieee80211_hw*, struct ieee80211_vif*, enum nl80211_iftype, bool p2p );
    void ( *configure_filter )( struct ieee80211_hw*, unsigned int changed, unsigned int* total, u64 multicast );
    void ( *bss_info_changed )( struct ieee80211_hw*, struct ieee80211_vif*, struct ieee80211_bss_conf*, u64 changed );
    int  ( *start_ap )( struct ieee80211_hw*, struct ieee80211_vif*, struct ieee80211_bss_conf* );
    void ( *stop_ap )( struct ieee80211_hw*, struct ieee80211_vif*, struct ieee80211_bss_conf* );
    int  ( *conf_tx )( struct ieee80211_hw*, struct ieee80211_vif*, unsigned int link, u16 ac, const struct ieee80211_tx_queue_params* );
    int  ( *sta_add )( struct ieee80211_hw*, struct ieee80211_vif*, struct ieee80211_sta* );
    int  ( *sta_remove )( struct ieee80211_hw*, struct ieee80211_vif*, struct ieee80211_sta* );
    int  ( *set_tim )( struct ieee80211_hw*, struct ieee80211_sta*, bool );
    int  ( *set_key )( struct ieee80211_hw*, enum set_key_cmd, struct ieee80211_vif*, struct ieee80211_sta*, struct ieee80211_key_conf* );
    int  ( *ampdu_action )( struct ieee80211_hw*, struct ieee80211_vif*, struct ieee80211_ampdu_params* );
    bool ( *can_aggregate_in_amsdu )( struct ieee80211_hw*, struct sk_buff*, struct sk_buff* );
    void ( *sw_scan_start )( struct ieee80211_hw*, struct ieee80211_vif*, const u8* mac );
    void ( *sw_scan_complete )( struct ieee80211_hw*, struct ieee80211_vif* );
    void ( *mgd_prepare_tx )( struct ieee80211_hw*, struct ieee80211_vif*, struct ieee80211_prep_tx_info* );
    int  ( *set_rts_threshold )( struct ieee80211_hw*, u32 );
    void ( *sta_statistics )( struct ieee80211_hw*, struct ieee80211_vif*, struct ieee80211_sta*, struct station_info* );
    void ( *flush )( struct ieee80211_hw*, struct ieee80211_vif*, u32 queues, bool drop );
    int  ( *set_bitrate_mask )( struct ieee80211_hw*, struct ieee80211_vif*, const struct cfg80211_bitrate_mask* );
    int  ( *set_antenna )( struct ieee80211_hw*, u32, u32 );
    int  ( *get_antenna )( struct ieee80211_hw*, u32*, u32* );
    void ( *reconfig_complete )( struct ieee80211_hw*, enum ieee80211_reconfig_type );
    int  ( *hw_scan )( struct ieee80211_hw*, struct ieee80211_vif*, struct ieee80211_scan_request* );
    void ( *cancel_hw_scan )( struct ieee80211_hw*, struct ieee80211_vif* );
    void ( *sta_rc_update )( struct ieee80211_hw*, struct ieee80211_vif*, struct ieee80211_sta*, u32 changed );
    int  ( *set_sar_specs )( struct ieee80211_hw*, const struct cfg80211_sar_specs* );
};

/* rtwlane.c */
struct ieee80211_hw* ieee80211_alloc_hw( size_t privSize, const struct ieee80211_ops* ops );
void ieee80211_free_hw( struct ieee80211_hw* hw );
int  ieee80211_register_hw( struct ieee80211_hw* hw );
void ieee80211_unregister_hw( struct ieee80211_hw* hw );
void ieee80211_rx_napi( struct ieee80211_hw* hw, struct ieee80211_sta* sta, struct sk_buff* skb, struct napi_struct* napi );
void ieee80211_restart_hw( struct ieee80211_hw* hw );
void ieee80211_connection_loss( struct ieee80211_vif* vif );
void ieee80211_iterate_active_interfaces_atomic( struct ieee80211_hw* hw, u32 flags,
        void ( *iterator )( void* data, u8* mac, struct ieee80211_vif* vif ), void* data );
void ieee80211_iterate_stations_atomic( struct ieee80211_hw* hw, void ( *iterator )( void* data, struct ieee80211_sta* sta ), void* data );
struct ieee80211_sta* ieee80211_find_sta_by_ifaddr( struct ieee80211_hw* hw, const u8* addr, const u8* localAddr );
#define ieee80211_find_sta( vif, a )            ieee80211_find_sta_by_ifaddr( NULL, a, NULL )
struct sk_buff* ieee80211_pspoll_get( struct ieee80211_hw* hw, struct ieee80211_vif* vif );
struct sk_buff* ieee80211_nullfunc_get( struct ieee80211_hw* hw, struct ieee80211_vif* vif, int link, bool qos );
struct sk_buff* ieee80211_probereq_get( struct ieee80211_hw* hw, const u8* src, const u8* ssid, size_t ssidLen, size_t tailroom );

#define ieee80211_iter_keys_rcu( hw, vif, iter, data ) do { ( void )( iter ); } while( 0 )     /* 하드웨어에 키를 넣지 않는다 */
#define ieee80211_queue_work( hw, w )           ( ( void )jg_queue( w, 0, false ) )
#define ieee80211_queue_delayed_work( hw, w, d ) ( ( void )jg_queue( &( w )->work, d, false ) )
#define ieee80211_free_txskb( hw, skb )         kfree_skb( skb )
#define ieee80211_tx_status_irqsafe( hw, skb )  kfree_skb( skb )
#define ieee80211_stop_queue( hw, q )           do {} while( 0 )        /* 링이 차면 보내기가 실패한다 */
#define ieee80211_wake_queue( hw, q )           do { ( void )( hw ); ( void )( q ); } while( 0 )
#define ieee80211_stop_queues( hw )             do {} while( 0 )
#define ieee80211_wake_queues( hw )             do {} while( 0 )
#define ieee80211_scan_completed( hw, info )    do { ( void )( info ); } while( 0 )
#define ieee80211_cqm_rssi_notify( v, e, r, g ) do {} while( 0 )
#define ieee80211_request_smps( v, l, m )       do {} while( 0 )
/* 공유기 방식(AP)과 보내는 쪽 묶음(A-MPDU)은 쓰지 않는다 */
#define ieee80211_beacon_get_tim( hw, v, t, l, k ) ( ( struct sk_buff* )NULL )
#define ieee80211_proberesp_get( hw, v )        ( ( struct sk_buff* )NULL )
#define ieee80211_start_tx_ba_session( s, t, o ) ( -EINVAL )
#define ieee80211_stop_tx_ba_cb_irqsafe( v, a, t ) do {} while( 0 )
#define ieee80211_tx_dequeue( hw, q )           ( ( struct sk_buff* )NULL )
#define ieee80211_txq_get_depth( q, n, b )      do { ( void )( q ); *( n ) = 0; } while( 0 )

#endif /* JG80211_H */
