param($Exe,$Folder)
$ErrorActionPreference='Stop'
$assembly=[Reflection.Assembly]::Load([IO.File]::ReadAllBytes($Exe))
foreach($key in $assembly.GetManifestResourceNames()){
 if($key -notin @('LauncherPayload','InputHelperBuildScript','InputHelperEdits','InputHelperCursorResponse','payload','emblem','rc')){throw "Unknown resource $key"}
 $inputStream=$assembly.GetManifestResourceStream($key)
 $target=[IO.File]::Create((Join-Path $Folder $key))
 try{$inputStream.CopyTo($target)}finally{$target.Dispose();$inputStream.Dispose()}
}
