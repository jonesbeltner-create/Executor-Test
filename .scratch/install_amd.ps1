$msi = 'C:\Users\rayan\unitedone-signing\AppleMobileDeviceSupport64.msi'
$log = 'C:\Users\rayan\unitedone-signing\amd.log'
$p = Start-Process msiexec -ArgumentList "/i `"$msi`" /qn /norestart /l*v `"$log`"" -Wait -PassThru
Write-Output ("exit=" + $p.ExitCode)
