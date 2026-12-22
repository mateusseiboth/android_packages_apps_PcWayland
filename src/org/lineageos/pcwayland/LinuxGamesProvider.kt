package org.lineageos.pcwayland

import android.content.ContentProvider
import android.content.ContentValues
import android.database.Cursor
import android.database.MatrixCursor
import android.net.Uri
import android.os.ParcelFileDescriptor
import org.lineageos.pcwayland.core.AppShortcut
import java.io.FileNotFoundException

/**
 * The Linux games, for the game hub (PcGames, README "Games"): content://org.lineageos.pcwayland.games/games
 * lists the launcher entries whose desktop file has the Game category (id, label, container), and
 * content://org.lineageos.pcwayland.games/icon/<id> is a game's icon (PNG). The hub then starts LaunchAction
 * with the id. Read only, for the system's apps that hold ACCESS_SHORTCUTS, like LinuxAppsProvider.
 */
class LinuxGamesProvider : ContentProvider() {
    override fun onCreate() = true

    override fun query(uri: Uri, projection: Array<String>?, selection: String?, selectionArgs: Array<String>?, sortOrder: String?): Cursor? {
        if (uri.pathSegments != listOf(GAMES)) return null
        val cursor = MatrixCursor(COLUMNS)
        AppCatalog(context!!).shortcuts().filter(::isGame).forEach { cursor.addRow(arrayOf(it.id, it.label, it.app.container)) }
        return cursor
    }

    override fun openFile(uri: Uri, mode: String): ParcelFileDescriptor {
        val segments = uri.pathSegments
        if (mode != READ || segments.size != 2 || segments[0] != ICON) throw FileNotFoundException(uri.toString())
        val catalog = AppCatalog(context!!)
        val game = catalog.find(segments[1])?.takeIf(::isGame) ?: throw FileNotFoundException(uri.toString())
        val file = catalog.iconFileOf(game.id) ?: throw FileNotFoundException(uri.toString())
        return ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY)
    }

    override fun getType(uri: Uri): String? = if (uri.pathSegments.firstOrNull() == ICON) "image/png" else null
    override fun insert(uri: Uri, values: ContentValues?): Uri? = null
    override fun delete(uri: Uri, selection: String?, selectionArgs: Array<String>?) = 0
    override fun update(uri: Uri, values: ContentValues?, selection: String?, selectionArgs: Array<String>?) = 0

    // The freedesktop main category of games; Steam has it too, so the hub lists Steam itself.
    private fun isGame(shortcut: AppShortcut) = !shortcut.app.isHidden && GAME_CATEGORY in shortcut.app.categories

    private companion object {
        const val GAMES = "games"
        const val ICON = "icon"
        const val READ = "r"
        const val GAME_CATEGORY = "Game"
        val COLUMNS = arrayOf("id", "label", "container")
    }
}
