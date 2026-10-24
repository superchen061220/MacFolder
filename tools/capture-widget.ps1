Add-Type -AssemblyName System.Drawing
$bmp = New-Object System.Drawing.Bitmap(220, 220)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen(150, 220, 0, 0, (New-Object System.Drawing.Size(220, 220)))
$bmp.Save('C:/Users/19155/Desktop/MacFolder/build/glass-live.png')
$g.Dispose(); $bmp.Dispose()
Write-Output 'saved'
