/*
 * onyx 6.18: cfg80211 ops whose prototypes changed after 5.15 (MLO link
 * ids, radio indices, wireless_dev for key and station ops, ...). gen4m's
 * own functions keep their prototypes; these wrappers adapt them. onyx is
 * not an MLO device: link ids and radio indices are ignored.
 */
static int onyx_cfg_add_key(struct wiphy *wiphy, struct wireless_dev *wdev,
	int link_id, u8 key_index, bool pairwise, const u8 *mac_addr,
	struct key_params *params)
{
	return mtk_cfg_add_key(wiphy, wdev->netdev, key_index, pairwise,
			       mac_addr, params);
}

static int onyx_cfg_get_key(struct wiphy *wiphy, struct wireless_dev *wdev,
	int link_id, u8 key_index, bool pairwise, const u8 *mac_addr,
	void *cookie, void (*callback)(void *cookie, struct key_params *))
{
	return mtk_cfg_get_key(wiphy, wdev->netdev, key_index, pairwise,
			       mac_addr, cookie, callback);
}

static int onyx_cfg_del_key(struct wiphy *wiphy, struct wireless_dev *wdev,
	int link_id, u8 key_index, bool pairwise, const u8 *mac_addr)
{
	return mtk_cfg_del_key(wiphy, wdev->netdev, key_index, pairwise,
			       mac_addr);
}

static int onyx_cfg_set_default_mgmt_key(struct wiphy *wiphy,
	struct wireless_dev *wdev, int link_id, u8 key_index)
{
	return mtk_cfg_set_default_mgmt_key(wiphy, wdev->netdev, key_index);
}

static int onyx_cfg_set_default_key(struct wiphy *wiphy,
	struct net_device *ndev, int link_id, u8 key_index, bool unicast,
	bool multicast)
{
	return mtk_cfg_set_default_key(wiphy, ndev, key_index, unicast,
				       multicast);
}

static int onyx_cfg_get_station(struct wiphy *wiphy,
	struct wireless_dev *wdev, const u8 *mac, struct station_info *sinfo)
{
	return mtk_cfg_get_station(wiphy, wdev->netdev, mac, sinfo);
}

#if CFG_SUPPORT_TDLS
static int onyx_cfg_change_station(struct wiphy *wiphy,
	struct wireless_dev *wdev, const u8 *mac,
	struct station_parameters *params)
{
	return mtk_cfg_change_station(wiphy, wdev->netdev, mac, params);
}

static int onyx_cfg_add_station(struct wiphy *wiphy,
	struct wireless_dev *wdev, const u8 *mac,
	struct station_parameters *params)
{
	return mtk_cfg_add_station(wiphy, wdev->netdev, mac, params);
}

static int onyx_cfg_tdls_mgmt(struct wiphy *wiphy, struct net_device *ndev,
	const u8 *peer, int link_id, u8 action_code, u8 dialog_token,
	u16 status_code, u32 peer_capability, bool initiator, const u8 *buf,
	size_t len)
{
	return mtk_cfg_tdls_mgmt(wiphy, ndev, peer, action_code, dialog_token,
				 status_code, peer_capability, initiator, buf,
				 len);
}
#endif

static int onyx_cfg_del_station(struct wiphy *wiphy,
	struct wireless_dev *wdev, struct station_del_parameters *params)
{
	return mtk_cfg_del_station(wiphy, wdev->netdev, params);
}

static int onyx_cfg_remain_on_channel(struct wiphy *wiphy,
	struct wireless_dev *wdev, struct ieee80211_channel *chan,
	unsigned int duration, u64 *cookie, const u8 *rx_addr)
{
	return mtk_cfg_remain_on_channel(wiphy, wdev, chan, duration, cookie);
}

#if (CFG_SUPPORT_DFS_MASTER == 1)
static int onyx_cfg_start_radar_detection(struct wiphy *wiphy,
	struct net_device *dev, struct cfg80211_chan_def *chandef,
	u32 cac_time_ms, int link_id)
{
	return mtk_cfg_start_radar_detection(wiphy, dev, chandef, cac_time_ms);
}
#endif

static int onyx_cfg_change_beacon(struct wiphy *wiphy, struct net_device *dev,
	struct cfg80211_ap_update *info)
{
	return mtk_cfg_change_beacon(wiphy, dev, &info->beacon);
}

static int onyx_cfg_stop_ap(struct wiphy *wiphy, struct net_device *dev,
	unsigned int link_id)
{
	return mtk_cfg_stop_ap(wiphy, dev);
}

static int onyx_cfg_set_wiphy_params(struct wiphy *wiphy, int radio_idx,
	u32 changed)
{
	return mtk_cfg_set_wiphy_params(wiphy, changed);
}

static int onyx_cfg_set_bitrate_mask(struct wiphy *wiphy,
	struct net_device *dev, unsigned int link_id, const u8 *peer,
	const struct cfg80211_bitrate_mask *mask)
{
	return mtk_cfg_set_bitrate_mask(wiphy, dev, peer, mask);
}

static int onyx_cfg_set_txpower(struct wiphy *wiphy, struct wireless_dev *wdev,
	int radio_idx, enum nl80211_tx_power_setting type, int mbm)
{
	return mtk_cfg_set_txpower(wiphy, wdev, type, mbm);
}

static int onyx_cfg_get_txpower(struct wiphy *wiphy, struct wireless_dev *wdev,
	int radio_idx, unsigned int link_id, int *dbm)
{
	return mtk_cfg_get_txpower(wiphy, wdev, dbm);
}
