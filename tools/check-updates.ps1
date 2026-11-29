param([version]$CurrentVersion='0.5.11',[switch]$Quiet,[switch]$CheckOnly)
$ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
. (Join-Path $PSScriptRoot 'update-security.ps1')
try{
 try{$release=Invoke-RestMethod -Uri 'https://api.github.com/repos/sjhdeux0114/EoriniZip/releases/latest' -TimeoutSec 15 -Headers @{'User-Agent'='EoriniZip-update-check';'Accept'='application/vnd.github+json'}}catch{
  if($_.Exception.Response -and [int]$_.Exception.Response.StatusCode -eq 404){
   if($CheckOnly){[pscustomobject]@{Current=$CurrentVersion.ToString();Latest=$null;UpdateAvailable=$false;Status='No public stable release'} | ConvertTo-Json -Compress}elseif(-not $Quiet){Add-Type -AssemblyName PresentationFramework;[System.Windows.MessageBox]::Show('공개 안정 릴리즈가 아직 없습니다. 개발 릴리즈는 GitHub 릴리즈 페이지에서 확인하세요.','어린이zip 업데이트') | Out-Null}
   exit 0
  }
  throw
 }
 if($release.tag_name -notmatch '^v?(\d+\.\d+(?:\.\d+){0,2})$'){throw 'The release version is not recognized.'}
 $next=[version]$Matches[1]
 if($CheckOnly){[pscustomobject]@{Current=$CurrentVersion.ToString();Latest=$next.ToString();UpdateAvailable=($next -gt $CurrentVersion)} | ConvertTo-Json -Compress;exit 0}
 Add-Type -AssemblyName PresentationFramework
 if($next -le $CurrentVersion){if(-not $Quiet){[System.Windows.MessageBox]::Show('현재 최신 버전입니다.','어린이zip 업데이트') | Out-Null};exit 0}
 if([System.Windows.MessageBox]::Show(('새 버전(v'+$next+')이 있습니다. 지금 자동 업데이트할까요?'),'어린이zip 자동 업데이트','OKCancel','Information') -ne 'OK'){exit 0}
 $name='EoriniZip-'+$next.ToString()+'-windows-x64-setup.exe'
 $asset=@($release.assets | Where-Object {$_.name -eq $name})
 if($asset.Count -ne 1){throw 'The Windows x64 installer asset is missing.'}
 $uri=[uri]$asset[0].browser_download_url
 if($uri.Scheme -ne 'https' -or $uri.Host -ne 'github.com' -or -not $uri.AbsolutePath.StartsWith('/sjhdeux0114/EoriniZip/releases/download/',[StringComparison]::Ordinal)){throw 'Unexpected installer download location.'}
 $folder=Join-Path ([IO.Path]::GetTempPath()) ('EoriniZip-update-'+[guid]::NewGuid().ToString('N'))
 New-Item -ItemType Directory -Path $folder | Out-Null
 $installer=Join-Path $folder $name
 Invoke-WebRequest -UseBasicParsing -Uri $uri.AbsoluteUri -TimeoutSec 600 -OutFile $installer
 $sumAsset=@($release.assets | Where-Object {$_.name -like 'SHA256SUMS*.txt' -and $_.name -notlike '*macos*'}) | Select-Object -First 1
 if($sumAsset){
  $sumText=(Invoke-WebRequest -UseBasicParsing -Uri $sumAsset.browser_download_url -TimeoutSec 30).Content
  foreach($line in ($sumText -split "`r?`n")){
   if($line -match '^\s*([0-9a-fA-F]{64})\s+\*?(.+?)\s*$' -and $Matches[2] -ieq $name){
    $actual=(Get-FileHash -LiteralPath $installer -Algorithm SHA256).Hash
    if(-not [string]::Equals($actual,$Matches[1],[StringComparison]::OrdinalIgnoreCase)){
     Remove-Item -LiteralPath $installer -Force -ErrorAction SilentlyContinue
     throw '다운로드한 설치 파일의 SHA-256 무결성 검증에 실패했습니다.'
    }
    break
   }
  }
 }
 $exePath=Join-Path $PSScriptRoot 'EoriniZip.exe'
 if(Test-Path -LiteralPath $exePath){
  $installed=Get-AuthenticodeSignature -LiteralPath $exePath
  if($installed.Status -eq 'Valid' -and $installed.SignerCertificate){
   $signature=Get-AuthenticodeSignature -LiteralPath $installer
   try{Assert-UpdateSignatures -Installed $installed -Downloaded $signature}catch{Remove-Item -LiteralPath $installer -Force;throw}
  }
 }
 Start-Process -FilePath $installer -ArgumentList '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS'
}catch{
 if($CheckOnly){Write-Error $_}elseif(-not $Quiet -or $folder){Add-Type -AssemblyName PresentationFramework;[System.Windows.MessageBox]::Show($_.Exception.Message,'어린이zip 업데이트') | Out-Null}
 exit 1
}
