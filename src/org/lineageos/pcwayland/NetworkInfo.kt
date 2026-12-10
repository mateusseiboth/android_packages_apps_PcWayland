package org.lineageos.pcwayland

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities

/**
 * The name servers of the network the containers use, for their resolv.conf (at most three, no scoped addresses).
 * Same choice as PcTerminal's: the containers leave through the physical network even while a VPN is active, so a
 * VPN's own name server is not one they can reach.
 */
fun findDnsServers(context: Context): List<String> {
    val connectivity = context.getSystemService(ConnectivityManager::class.java) ?: return emptyList()
    val properties = findContainerNetwork(connectivity)?.let(connectivity::getLinkProperties) ?: return emptyList()
    return properties.dnsServers.mapNotNull { it.hostAddress }.filterNot { '%' in it }.take(MAX_DNS)
}

private fun findContainerNetwork(connectivity: ConnectivityManager): Network? {
    val active = connectivity.activeNetwork ?: return null
    if (!isVpn(connectivity, active)) return active
    @Suppress("DEPRECATION")
    return connectivity.allNetworks.firstOrNull { isPhysicalInternet(connectivity, it) } ?: active
}

private fun isVpn(connectivity: ConnectivityManager, network: Network): Boolean =
    connectivity.getNetworkCapabilities(network)?.hasTransport(NetworkCapabilities.TRANSPORT_VPN) == true

private fun isPhysicalInternet(connectivity: ConnectivityManager, network: Network): Boolean {
    val capabilities = connectivity.getNetworkCapabilities(network) ?: return false
    return capabilities.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_VPN) &&
        capabilities.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
}

private const val MAX_DNS = 3
