package com.example.ui

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.DarkMode
import androidx.compose.material.icons.filled.Dns
import androidx.compose.material.icons.filled.ExpandLess
import androidx.compose.material.icons.filled.ExpandMore
import androidx.compose.material.icons.filled.LightMode
import androidx.compose.material.icons.filled.Lock
import androidx.compose.material.icons.filled.Mail
import androidx.compose.material.icons.filled.Person
import androidx.compose.material.icons.filled.Radar
import androidx.compose.material.icons.rounded.FlutterDash
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.example.model.BackendMode
import com.example.ui.theme.CanaryGoldDark
import com.example.ui.theme.CanaryYellow
import com.example.ui.theme.JetBrainsMonoFontFamily

@Composable
fun AuthScreen(
    darkMode: Boolean,
    hasUsers: Boolean?,
    backendMode: BackendMode,
    nodeRedUrl: String,
    submitting: Boolean,
    authError: String?,
    scanningServers: Boolean,
    connectingServer: Boolean,
    foundServers: List<String>,
    serverError: String?,
    onToggleDark: (Boolean) -> Unit,
    onLogin: (String, String) -> Unit,
    onRegister: (String, String, String) -> Unit,
    onClearError: () -> Unit,
    onScanServers: () -> Unit,
    onConnectServer: (String, () -> Unit) -> Unit,
    onDisconnectServer: () -> Unit,
) {
    var isRegisterMode by remember { mutableStateOf(hasUsers == false) }
    var name by remember { mutableStateOf("") }
    var email by remember { mutableStateOf("") }
    var password by remember { mutableStateOf("") }
    var serverOpen by remember { mutableStateOf(false) }
    var serverInput by remember { mutableStateOf(nodeRedUrl.ifBlank { "http://192.168.42.1:1880" }) }

    LaunchedEffect(hasUsers) {
        if (hasUsers == false) isRegisterMode = true
    }

    LaunchedEffect(nodeRedUrl) {
        if (nodeRedUrl.isNotBlank()) serverInput = nodeRedUrl
    }

    Surface(
        modifier = Modifier.fillMaxSize(),
        color = MaterialTheme.colorScheme.background,
    ) {
        Column(
            modifier = Modifier
                .fillMaxSize()
                .safeDrawingPadding()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 20.dp, vertical = 16.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.SpaceBetween,
        ) {
            // Top Brand Header
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .widthIn(max = 600.dp),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                    Surface(
                        shape = RoundedCornerShape(12.dp),
                        color = MaterialTheme.colorScheme.surface,
                        shadowElevation = 2.dp,
                        modifier = Modifier.size(38.dp),
                    ) {
                        Box(contentAlignment = Alignment.Center) {
                            Icon(
                                imageVector = Icons.Rounded.FlutterDash,
                                contentDescription = "ChickSight Mobile Logo",
                                tint = CanaryGoldDark,
                                modifier = Modifier.size(22.dp),
                            )
                        }
                    }
                    Text(
                        text = "ChickSight Mobile",
                        style = MaterialTheme.typography.titleLarge,
                        fontWeight = FontWeight.SemiBold,
                    )
                }

                // Theme Toggle Pill
                Surface(
                    shape = CircleShape,
                    color = MaterialTheme.colorScheme.surface,
                    shadowElevation = 2.dp,
                ) {
                    Row(
                        modifier = Modifier.padding(4.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        IconButton(
                            onClick = { onToggleDark(true) },
                            modifier = Modifier.testTag("auth_dark_mode_button"),
                        ) {
                            Box(
                                modifier = Modifier
                                    .size(32.dp)
                                    .clip(CircleShape)
                                    .background(if (darkMode) MaterialTheme.colorScheme.surfaceContainerHigh else Color.Transparent),
                                contentAlignment = Alignment.Center,
                            ) {
                                Icon(
                                    imageVector = Icons.Filled.DarkMode,
                                    contentDescription = "Mode Gelap",
                                    tint = if (darkMode) CanaryYellow else MaterialTheme.colorScheme.onSurfaceVariant,
                                    modifier = Modifier.size(18.dp),
                                )
                            }
                        }
                        IconButton(
                            onClick = { onToggleDark(false) },
                            modifier = Modifier.testTag("auth_light_mode_button"),
                        ) {
                            Box(
                                modifier = Modifier
                                    .size(32.dp)
                                    .clip(CircleShape)
                                    .background(if (!darkMode) CanaryYellow else Color.Transparent),
                                contentAlignment = Alignment.Center,
                            ) {
                                Icon(
                                    imageVector = Icons.Filled.LightMode,
                                    contentDescription = "Mode Terang",
                                    tint = if (!darkMode) Color(0xFF0A0A0A) else MaterialTheme.colorScheme.onSurfaceVariant,
                                    modifier = Modifier.size(18.dp),
                                )
                            }
                        }
                    }
                }
            }

            Spacer(modifier = Modifier.height(20.dp))

            // Main Auth Card
            Surface(
                modifier = Modifier
                    .fillMaxWidth()
                    .widthIn(max = 460.dp),
                shape = RoundedCornerShape(28.dp),
                color = MaterialTheme.colorScheme.surface,
                shadowElevation = 4.dp,
            ) {
                Column(
                    modifier = Modifier.padding(24.dp),
                    verticalArrangement = Arrangement.spacedBy(16.dp),
                ) {
                    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        Text(
                            text = when {
                                hasUsers == false -> "Buat Akun Admin Hatchery"
                                !isRegisterMode -> "Masuk Operator DOC"
                                else -> "Daftar Akun Operator"
                            },
                            style = MaterialTheme.typography.headlineMedium,
                        )
                        Text(
                            text = if (hasUsers == false) {
                                "Pengguna pertama otomatis menjadi pengelola utama sistem penghitung anak ayam DOC."
                            } else {
                                "Pantau hitungan anak ayam DOC di jalur prosotan langsung dari kamera."
                            },
                            style = MaterialTheme.typography.bodyMedium,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }

                    if (hasUsers != false) {
                        Row(
                            modifier = Modifier
                                .fillMaxWidth()
                                .clip(RoundedCornerShape(14.dp))
                                .background(MaterialTheme.colorScheme.surfaceVariant)
                                .padding(4.dp),
                            horizontalArrangement = Arrangement.spacedBy(4.dp),
                        ) {
                            val tabModifier = Modifier
                                .weight(1f)
                                .height(48.dp)
                                .clip(RoundedCornerShape(10.dp))

                            Box(
                                modifier = tabModifier
                                    .background(if (!isRegisterMode) MaterialTheme.colorScheme.surface else Color.Transparent)
                                    .clickable {
                                        isRegisterMode = false
                                        onClearError()
                                    }
                                    .testTag("auth_tab_login"),
                                contentAlignment = Alignment.Center,
                            ) {
                                Text(
                                    text = "Masuk",
                                    style = MaterialTheme.typography.labelLarge,
                                    color = if (!isRegisterMode) MaterialTheme.colorScheme.onSurface else MaterialTheme.colorScheme.onSurfaceVariant,
                                )
                            }

                            Box(
                                modifier = tabModifier
                                    .background(if (isRegisterMode) MaterialTheme.colorScheme.surface else Color.Transparent)
                                    .clickable {
                                        isRegisterMode = true
                                        onClearError()
                                    }
                                    .testTag("auth_tab_register"),
                                contentAlignment = Alignment.Center,
                            ) {
                                Text(
                                    text = "Daftar Operator",
                                    style = MaterialTheme.typography.labelLarge,
                                    color = if (isRegisterMode) MaterialTheme.colorScheme.onSurface else MaterialTheme.colorScheme.onSurfaceVariant,
                                )
                            }
                        }
                    }

                    if (!authError.isNullOrBlank()) {
                        Surface(
                            shape = RoundedCornerShape(12.dp),
                            color = MaterialTheme.colorScheme.errorContainer,
                            modifier = Modifier.fillMaxWidth(),
                        ) {
                            Text(
                                text = authError,
                                style = MaterialTheme.typography.bodySmall,
                                color = MaterialTheme.colorScheme.onErrorContainer,
                                modifier = Modifier.padding(horizontal = 14.dp, vertical = 10.dp),
                            )
                        }
                    }

                    val fieldColors = OutlinedTextFieldDefaults.colors(
                        focusedBorderColor = CanaryYellow,
                        unfocusedBorderColor = MaterialTheme.colorScheme.outline,
                        focusedContainerColor = MaterialTheme.colorScheme.surfaceVariant,
                        unfocusedContainerColor = MaterialTheme.colorScheme.surfaceVariant,
                    )

                    if (isRegisterMode) {
                        OutlinedTextField(
                            value = name,
                            onValueChange = { name = it },
                            label = { Text("Nama Lengkap") },
                            placeholder = { Text("Budi Santoso") },
                            leadingIcon = { Icon(Icons.Filled.Person, contentDescription = null) },
                            singleLine = true,
                            shape = RoundedCornerShape(14.dp),
                            colors = fieldColors,
                            keyboardOptions = KeyboardOptions(imeAction = ImeAction.Next),
                            modifier = Modifier
                                .fillMaxWidth()
                                .testTag("auth_name_input"),
                        )
                    }

                    OutlinedTextField(
                        value = email,
                        onValueChange = { email = it },
                        label = { Text("Email Operator") },
                        placeholder = { Text("operator@hatchery.id") },
                        leadingIcon = { Icon(Icons.Filled.Mail, contentDescription = null) },
                        singleLine = true,
                        shape = RoundedCornerShape(14.dp),
                        colors = fieldColors,
                        keyboardOptions = KeyboardOptions(
                            keyboardType = KeyboardType.Email,
                            imeAction = ImeAction.Next,
                        ),
                        modifier = Modifier
                            .fillMaxWidth()
                            .testTag("auth_email_input"),
                    )

                    OutlinedTextField(
                        value = password,
                        onValueChange = { password = it },
                        label = { Text("Kata Sandi") },
                        placeholder = { Text("Minimal 8 karakter") },
                        leadingIcon = { Icon(Icons.Filled.Lock, contentDescription = null) },
                        visualTransformation = PasswordVisualTransformation(),
                        singleLine = true,
                        shape = RoundedCornerShape(14.dp),
                        colors = fieldColors,
                        keyboardOptions = KeyboardOptions(
                            keyboardType = KeyboardType.Password,
                            imeAction = ImeAction.Done,
                        ),
                        keyboardActions = KeyboardActions(
                            onDone = {
                                if (!submitting) {
                                    if (isRegisterMode) onRegister(name, email, password)
                                    else onLogin(email, password)
                                }
                            }
                        ),
                        modifier = Modifier
                            .fillMaxWidth()
                            .testTag("auth_password_input"),
                    )

                    Button(
                        onClick = {
                            if (isRegisterMode) onRegister(name, email, password)
                            else onLogin(email, password)
                        },
                        enabled = !submitting,
                        shape = CircleShape,
                        colors = ButtonDefaults.buttonColors(
                            containerColor = CanaryYellow,
                            contentColor = Color(0xFF0A0A0A),
                        ),
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(50.dp)
                            .testTag("auth_submit_button"),
                    ) {
                        if (submitting) {
                            CircularProgressIndicator(
                                modifier = Modifier.size(18.dp),
                                strokeWidth = 2.dp,
                                color = Color(0xFF0A0A0A),
                            )
                            Spacer(modifier = Modifier.width(8.dp))
                        }
                        Text(
                            text = when {
                                submitting -> "Memproses..."
                                isRegisterMode -> "Buat Akun & Masuk"
                                else -> "Masuk ke Dashboard"
                            },
                            style = MaterialTheme.typography.labelLarge,
                        )
                    }

                    HorizontalDivider(color = MaterialTheme.colorScheme.outline)

                    // Node-RED Server Connector Accordion
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(48.dp)
                            .clip(RoundedCornerShape(12.dp))
                            .clickable { serverOpen = !serverOpen }
                            .padding(horizontal = 4.dp)
                            .testTag("auth_nodered_toggle"),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                    ) {
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                            modifier = Modifier.weight(1f),
                        ) {
                            Icon(
                                imageVector = if (backendMode == BackendMode.NODERED) {
                                    Icons.Filled.CheckCircle
                                } else {
                                    Icons.Filled.Dns
                                },
                                contentDescription = null,
                                tint = if (backendMode == BackendMode.NODERED) CanaryGoldDark else MaterialTheme.colorScheme.onSurfaceVariant,
                                modifier = Modifier.size(18.dp),
                            )
                            Text(
                                text = if (backendMode == BackendMode.NODERED) {
                                    "Server Node-RED: $nodeRedUrl"
                                } else {
                                    "Mode Lokal · Hubungkan Node-RED"
                                },
                                style = MaterialTheme.typography.bodySmall,
                                fontWeight = FontWeight.Medium,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                            )
                        }
                        Icon(
                            imageVector = if (serverOpen) Icons.Filled.ExpandLess else Icons.Filled.ExpandMore,
                            contentDescription = "Buka pengaturan Node-RED",
                            tint = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }

                    AnimatedVisibility(visible = serverOpen) {
                        Surface(
                            shape = RoundedCornerShape(16.dp),
                            color = MaterialTheme.colorScheme.surfaceVariant,
                            modifier = Modifier
                                .fillMaxWidth()
                                .border(1.dp, MaterialTheme.colorScheme.outline, RoundedCornerShape(16.dp)),
                        ) {
                            Column(
                                modifier = Modifier.padding(14.dp),
                                verticalArrangement = Arrangement.spacedBy(10.dp),
                            ) {
                                Row(
                                    verticalAlignment = Alignment.CenterVertically,
                                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                                ) {
                                    OutlinedTextField(
                                        value = serverInput,
                                        onValueChange = { serverInput = it },
                                        placeholder = { Text("http://192.168.1.50:1880") },
                                        singleLine = true,
                                        textStyle = MaterialTheme.typography.bodySmall.copy(
                                            fontFamily = JetBrainsMonoFontFamily,
                                        ),
                                        shape = RoundedCornerShape(12.dp),
                                        modifier = Modifier
                                            .weight(1f)
                                            .testTag("auth_nodered_url_input"),
                                    )
                                    OutlinedButton(
                                        onClick = onScanServers,
                                        enabled = !scanningServers,
                                        shape = RoundedCornerShape(12.dp),
                                        modifier = Modifier
                                            .height(52.dp)
                                            .testTag("auth_nodered_scan_button"),
                                    ) {
                                        if (scanningServers) {
                                            CircularProgressIndicator(modifier = Modifier.size(16.dp), strokeWidth = 2.dp)
                                        } else {
                                            Icon(Icons.Filled.Radar, contentDescription = null, modifier = Modifier.size(16.dp))
                                        }
                                        Spacer(modifier = Modifier.width(4.dp))
                                        Text("Pindai", style = MaterialTheme.typography.labelMedium)
                                    }
                                }

                                foundServers.forEach { url ->
                                    Surface(
                                        shape = RoundedCornerShape(12.dp),
                                        color = MaterialTheme.colorScheme.primaryContainer,
                                        modifier = Modifier
                                            .fillMaxWidth()
                                            .height(48.dp)
                                            .clickable { onConnectServer(url) { serverOpen = false } }
                                            .testTag("auth_found_server_item"),
                                    ) {
                                        Row(
                                            modifier = Modifier.padding(horizontal = 12.dp),
                                            verticalAlignment = Alignment.CenterVertically,
                                            horizontalArrangement = Arrangement.SpaceBetween,
                                        ) {
                                            Text(
                                                text = url,
                                                style = MaterialTheme.typography.bodySmall.copy(
                                                    fontFamily = JetBrainsMonoFontFamily,
                                                ),
                                            )
                                            Text(
                                                text = "Pilih",
                                                style = MaterialTheme.typography.labelMedium,
                                                fontWeight = FontWeight.Bold,
                                            )
                                        }
                                    }
                                }

                                if (!serverError.isNullOrBlank()) {
                                    Text(
                                        text = serverError,
                                        style = MaterialTheme.typography.bodySmall,
                                        color = MaterialTheme.colorScheme.error,
                                    )
                                }

                                Row(
                                    modifier = Modifier.fillMaxWidth(),
                                    horizontalArrangement = Arrangement.SpaceBetween,
                                    verticalAlignment = Alignment.CenterVertically,
                                ) {
                                    if (backendMode == BackendMode.NODERED) {
                                        TextButton(
                                            onClick = onDisconnectServer,
                                            modifier = Modifier.testTag("auth_nodered_disconnect_button"),
                                        ) {
                                            Text("Putuskan (Pakai Lokal)")
                                        }
                                    } else {
                                        Spacer(modifier = Modifier.width(1.dp))
                                    }
                                    Button(
                                        onClick = { onConnectServer(serverInput) { serverOpen = false } },
                                        enabled = !connectingServer && serverInput.isNotBlank(),
                                        shape = CircleShape,
                                        colors = ButtonDefaults.buttonColors(
                                            containerColor = CanaryYellow,
                                            contentColor = Color(0xFF0A0A0A),
                                        ),
                                        modifier = Modifier
                                            .height(48.dp)
                                            .testTag("auth_nodered_connect_button"),
                                    ) {
                                        Text(
                                            text = if (connectingServer) "Menghubungkan..." else "Hubungkan Node-RED",
                                            style = MaterialTheme.typography.labelMedium,
                                        )
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Spacer(modifier = Modifier.height(20.dp))

            Text(
                text = "ChickSight Mobile · Penghitung Anak Ayam DOC Otomatis",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
    }
}
