$msi = 'C:\Users\rayan\unitedone-signing\AppleMobileDeviceSupport64.msi'
$log = 'C:\Users\rayan\unitedone-signing\amd_elevated.log'
try {
  $p = Start-Process msiexec -ArgumentList "/i `"$msi`" /qn /norestart /l*v `"$log`"" -Verb RunAs -Wait -PassThru
  Write-Output ("exit=" + $p.ExitCode)
} catch {
  Write-Output ("error=" + $_.Exception.Message)
}
