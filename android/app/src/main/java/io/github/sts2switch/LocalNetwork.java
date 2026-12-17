// LocalNetwork.java -- what Android wants before a game on the local network works.
//
// MIT license; see LICENSE.
package io.github.sts2switch;

import android.content.Context;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;
import android.net.wifi.WifiManager;
import android.util.Log;

final class LocalNetwork extends ConnectivityManager.NetworkCallback {
	private final ConnectivityManager networks;
	private final WifiManager.MulticastLock broadcasts;
	private boolean open;

	LocalNetwork(Context c) {
		networks = c.getApplicationContext().getSystemService(ConnectivityManager.class);
		WifiManager wifi = c.getApplicationContext().getSystemService(WifiManager.class);
		// Many phones drop broadcasts to save power, and those are how games are found.
		broadcasts = wifi.createMulticastLock("sts2");
		broadcasts.setReferenceCounted(false);
	}

	void open() {
		if (open) return;
		open = true;
		broadcasts.acquire();
		networks.registerNetworkCallback(new NetworkRequest.Builder()
				.addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
				.removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
				.build(), this);
	}

	void close() {
		if (!open) return;
		open = false;
		broadcasts.release();
		networks.unregisterNetworkCallback(this);
	}

	// On a Wi-Fi without internet Android would send everything through mobile data.
	@Override
	public void onAvailable(Network n) {
		Log.i("sts2", "Wi-Fi: " + networks.bindProcessToNetwork(n));
	}

	@Override
	public void onLost(Network n) {
		networks.bindProcessToNetwork(null);
	}
}