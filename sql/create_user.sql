-- =============================================================
-- 为 vital-cloud 创建专用数据库账号（只需要 root 跑一次）
-- 用法（在项目根目录执行）：mysql -u root -p < sql/create_user.sql
-- 注意：把密码改成你自己的，并同步修改 backend/config.json 里的 mysql.password
-- =============================================================

CREATE USER IF NOT EXISTS 'vital'@'localhost' IDENTIFIED BY 'Vital@2026';

-- 只授予业务账号需要的权限：查、增、改、删（不含建表/删表权限）
GRANT SELECT, INSERT, UPDATE, DELETE ON vital_cloud.* TO 'vital'@'localhost';

FLUSH PRIVILEGES;
