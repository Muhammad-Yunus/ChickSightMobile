package com.example.ui.theme

import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Shapes
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp

private val ChickSightDarkColorScheme = darkColorScheme(
    primary = CanaryYellow,
    onPrimary = Color(0xFF0A0A0A),
    primaryContainer = CanaryYellowDarkTint,
    onPrimaryContainer = CanaryYellowLight,
    secondary = CanaryAmber,
    onSecondary = Color(0xFF0A0A0A),
    tertiary = ChuteLime,
    onTertiary = Color(0xFF0A0A0A),
    background = DarkBackground,
    onBackground = DarkOnBackground,
    surface = DarkSurface,
    onSurface = DarkOnSurface,
    surfaceVariant = DarkSurfaceVariant,
    onSurfaceVariant = DarkOnSurfaceVariant,
    surfaceContainerLow = DarkSurfaceVariant,
    surfaceContainer = DarkSurface,
    surfaceContainerHigh = DarkSurfaceContainer,
    outline = DarkOutline,
    error = AlertCriticalRed,
    onError = Color.White,
    errorContainer = AlertCriticalBgDark,
    onErrorContainer = Color(0xFFFCA5A5),
)

private val ChickSightLightColorScheme = lightColorScheme(
    primary = CanaryYellow,
    onPrimary = Color(0xFF0A0A0A),
    primaryContainer = CanaryYellowSoft,
    onPrimaryContainer = Color(0xFF713F12),
    secondary = CanaryAmber,
    onSecondary = Color(0xFF0A0A0A),
    tertiary = ChuteLime,
    onTertiary = Color(0xFF0A0A0A),
    background = LightBackground,
    onBackground = LightOnBackground,
    surface = LightSurface,
    onSurface = LightOnSurface,
    surfaceVariant = LightSurfaceVariant,
    onSurfaceVariant = LightOnSurfaceVariant,
    surfaceContainerLow = LightSurfaceVariant,
    surfaceContainer = LightSurface,
    surfaceContainerHigh = LightSurfaceContainer,
    outline = LightOutline,
    error = AlertCriticalRed,
    onError = Color.White,
    errorContainer = AlertCriticalBgLight,
    onErrorContainer = Color(0xFFB91C1C),
)

val ControlCornerShape = RoundedCornerShape(14.dp)

val ChickSightShapes = Shapes(
    extraSmall = ControlCornerShape,
    small = ControlCornerShape,
    medium = RoundedCornerShape(20.dp),
    large = RoundedCornerShape(24.dp),
    extraLarge = RoundedCornerShape(28.dp),
)

@Composable
fun ChickSightTheme(
    darkTheme: Boolean = isSystemInDarkTheme(),
    content: @Composable () -> Unit,
) {
    val colorScheme = if (darkTheme) ChickSightDarkColorScheme else ChickSightLightColorScheme
    MaterialTheme(
        colorScheme = colorScheme,
        typography = ChickSightTypography,
        shapes = ChickSightShapes,
        content = content,
    )
}
