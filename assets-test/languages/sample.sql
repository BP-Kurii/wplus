-- Sample: tricky but valid T-SQL.
-- A comment with brackets ( [ { and a quote ' that never closes
/* block comment with ) ] } and 'quotes' and -- dashes
   spanning several lines */

CREATE TABLE dbo.Customers (
    CustomerId INT IDENTITY(1, 1) NOT NULL,
    Name NVARCHAR(100) NOT NULL,
    Email NVARCHAR(200) NULL,
    Country CHAR(2) NOT NULL DEFAULT ('DE'),
    CreatedAt DATETIME2 NOT NULL DEFAULT (SYSUTCDATETIME()),
    CONSTRAINT PK_Customers PRIMARY KEY (CustomerId),
    CONSTRAINT UQ_Customers_Email UNIQUE (Email),
    CONSTRAINT CK_Customers_Country CHECK (LEN(Country) = 2 AND Country = UPPER(Country))
);

CREATE TABLE dbo.Orders (
    OrderId INT IDENTITY(1, 1) PRIMARY KEY,
    CustomerId INT NOT NULL,
    Total DECIMAL(10, 2) NOT NULL,
    Note NVARCHAR(MAX) NULL,
    OrderDate DATE NOT NULL,
    CONSTRAINT FK_Orders_Customers FOREIGN KEY (CustomerId)
        REFERENCES dbo.Customers (CustomerId) ON DELETE CASCADE
);

INSERT INTO dbo.Customers (Name, Email, Country)
VALUES
    ('O''Brien (Dublin)', 'ob@example.com', 'IE'),
    ('Smith -- not a comment', NULL, 'US'),
    ('Mueller /* also not */ GmbH', 'm@example.de', 'DE'),
    ('Quote '' and ( paren', 'q@example.com', 'GB');

INSERT INTO dbo.Orders (CustomerId, Total, Note, OrderDate)
VALUES (1, 10.50, 'first (test) order', '2026-01-02'),
       (1, 99.99, N'bracket ] and [ inside', '2026-02-03'),
       (2, 5.00, NULL, '2026-03-04');

-- Common table expression with window functions
WITH Ranked AS (
    SELECT
        o.OrderId,
        o.CustomerId,
        o.Total,
        ROW_NUMBER() OVER (PARTITION BY o.CustomerId ORDER BY o.Total DESC) AS rn,
        SUM(o.Total) OVER (PARTITION BY o.CustomerId) AS CustomerTotal,
        LAG(o.Total, 1, 0) OVER (ORDER BY o.OrderDate) AS PreviousTotal
    FROM dbo.Orders AS o
),
Big AS (
    SELECT CustomerId FROM Ranked WHERE CustomerTotal > (SELECT AVG(Total) FROM dbo.Orders)
)
SELECT
    c.Name,
    r.Total,
    r.rn,
    CASE
        WHEN r.Total >= 100 THEN 'large'
        WHEN r.Total >= 10 AND r.Total < 100 THEN 'medium'
        ELSE 'small'
    END AS Size,
    CASE c.Country WHEN 'DE' THEN 1 ELSE 0 END AS IsHome,
    '--' + c.Name + '(' AS Weird,
    [c].[Name] AS [Bracketed (Name)]
FROM dbo.Customers AS c
JOIN Ranked AS r ON r.CustomerId = c.CustomerId
WHERE c.CustomerId IN (SELECT CustomerId FROM Big)
  AND EXISTS (SELECT 1 FROM dbo.Orders o2 WHERE o2.CustomerId = c.CustomerId AND o2.Total > 1)
  AND c.Name NOT LIKE '%(%'
ORDER BY c.Name, r.rn;
GO

CREATE PROCEDURE dbo.AddOrder
    @CustomerId INT,
    @Total DECIMAL(10, 2),
    @Note NVARCHAR(MAX) = N'default ''note'' (none)'
AS
BEGIN
    SET NOCOUNT ON;
    DECLARE @NewId INT;

    BEGIN TRY
        BEGIN TRANSACTION;

        IF @Total <= 0
        BEGIN
            RAISERROR('Total must be positive (got %s)', 16, 1, @Note);
            RETURN;
        END
        ELSE IF @Total > 1000000
        BEGIN
            SET @Note = CONCAT(@Note, ' -- large');
        END

        INSERT INTO dbo.Orders (CustomerId, Total, Note, OrderDate)
        VALUES (@CustomerId, @Total, @Note, CAST(GETDATE() AS DATE));

        SET @NewId = SCOPE_IDENTITY();
        COMMIT TRANSACTION;
        SELECT @NewId AS OrderId;
    END TRY
    BEGIN CATCH
        IF @@TRANCOUNT > 0 ROLLBACK TRANSACTION;
        THROW;
    END CATCH
END;
GO
