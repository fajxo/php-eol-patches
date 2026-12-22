--TEST--
FPM: GHSA-626f-5vcj-8h2p - uploaded files are removed when the client aborts during request startup
--SKIPIF--
<?php include "skipif.inc"; ?>
--FILE--
<?php

include "include.inc";
include "ghsa-626f-5vcj-8h2p.inc";

$logfile = __DIR__.'/php-fpm.log.tmp';
$srcfile = __DIR__.'/php-fpm.tmp.php';
$port = 9000+PHP_INT_SIZE;
$uploadDir = sys_get_temp_dir() . '/fpm-ghsa-626f-5vcj-8h2p';
@mkdir($uploadDir);

$cfg = <<<EOT
[global]
error_log = $logfile
[unconfined]
listen = 127.0.0.1:$port
pm = static
pm.max_children = 1
php_admin_value[upload_tmp_dir] = $uploadDir
php_admin_flag[display_errors] = Off
php_admin_flag[log_errors] = On
EOT;

file_put_contents($srcfile, '<?php echo "script ran\n";');

$fpm = run_fpm($cfg, $tail, getenv('TEST_FPM_RUN_AS_ROOT') ? '--allow-to-run-as-root' : '');
if (is_resource($fpm)) {
	fpm_display_log($tail, 2);

	/* Each field nested too deep logs a warning to the FastCGI stderr stream while
	 * the body is parsed, and writing it to the closed connection aborts startup */
	$body = "--B\r\nContent-Disposition: form-data; name=\"f\"; filename=\"f.txt\"\r\n\r\nx\r\n";
	$field = "--B\r\nContent-Disposition: form-data; name=\"a" . str_repeat('[]', 65) . "\"\r\n\r\n1\r\n";
	$body .= str_repeat($field, 1000) . "--B--\r\n";
	ghsa626f_send_and_close($port, $srcfile, 'multipart/form-data; boundary=B', $body);

	if (!ghsa626f_wait_worker_exit($tail)) {
		echo "worker exit not logged\n";
	}
	var_dump(glob($uploadDir . '/*'));

	proc_terminate($fpm);
	stream_get_contents($tail);
	fclose($tail);
	proc_close($fpm);
}

?>
--EXPECTF--
[%d-%s-%d %d:%d:%d] NOTICE: fpm is running, pid %d
[%d-%s-%d %d:%d:%d] NOTICE: ready to handle connections
array(0) {
}
--CLEAN--
<?php
$logfile = __DIR__.'/php-fpm.log.tmp';
$srcfile = __DIR__.'/php-fpm.tmp.php';
@unlink($logfile);
@unlink($srcfile);
$uploadDir = sys_get_temp_dir() . '/fpm-ghsa-626f-5vcj-8h2p';
foreach ((array) glob($uploadDir . '/*') as $file) {
	@unlink($file);
}
@rmdir($uploadDir);
?>
