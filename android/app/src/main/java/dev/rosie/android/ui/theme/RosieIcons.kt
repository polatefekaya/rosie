package dev.rosie.android.ui.theme

import androidx.compose.foundation.layout.size
import androidx.compose.material3.Icon
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.graphics.vector.PathParser
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import dev.rosie.android.core.RosieIconId
import java.util.EnumMap

/**
 * Cached Compose `ImageVector` factory backed by the portable `RosieIconId` SVG path catalog.
 * Zero XML drawable bloat, zero emojis, uniform 1.75dp geometric stroke weight.
 */
object RosieIcons {
    private val cache = EnumMap<RosieIconId, ImageVector>(RosieIconId::class.java)

    fun vector(id: RosieIconId): ImageVector {
        synchronized(cache) {
            cache[id]?.let { return it }
            val builder = ImageVector.Builder(
                name = id.name,
                defaultWidth = 24.dp,
                defaultHeight = 24.dp,
                viewportWidth = 24f,
                viewportHeight = 24f,
            )
            for (pathData in id.svgPaths) {
                val nodes = PathParser().parsePathString(pathData).toNodes()
                if (id.filled) {
                    builder.addPath(
                        pathData = nodes,
                        fill = SolidColor(Color.White),
                    )
                } else {
                    builder.addPath(
                        pathData = nodes,
                        stroke = SolidColor(Color.White),
                        strokeLineWidth = 1.75f,
                        strokeLineCap = StrokeCap.Round,
                        strokeLineJoin = StrokeJoin.Round,
                    )
                }
            }
            val built = builder.build()
            cache[id] = built
            return built
        }
    }
}

@Composable
fun RosieIcon(
    id: RosieIconId,
    contentDescription: String? = null,
    modifier: Modifier = Modifier,
    tint: Color = LocalRosieColors.current.inkPrimary,
    size: Dp = 20.dp,
) {
    Icon(
        imageVector = RosieIcons.vector(id),
        contentDescription = contentDescription,
        tint = tint,
        modifier = modifier.size(size),
    )
}
