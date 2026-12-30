# sql: query CSV files with SQL

`zsv sql` runs a SQL `select` statement on one or more CSV files. The tables are named `data`,
`data2`, `data3` and so on, in the order of the files. Run `zsv help sql` for the options.

## Replace a slow correlated subquery

A correlated subquery that filters joined files on a column of the second or a later file can take
time that grows with the square of the number of rows. This statement counts, for each row, the
rows that have the same `b`, where `b` is a column of the second file:

```shell
zsv sql a.csv b.csv --join-indexes 1 \
  'select id, (select count(*) from data x where x.b = data.b) c from data'
```

For each outer row, the subquery reads the whole first file and looks up each of its rows in the
second. Reading the second file first would be faster, but could change the order of the rows that
a statement returns, so `zsv sql` keeps the slower order.

Group the rows once and join the result instead:

```shell
zsv sql a.csv b.csv --join-indexes 1 \
  'select data.id, coalesce(g.c, 0) c from data
   left join (select b, count(*) c from data group by b) g on g.b = data.b'
```

Both statements return the same rows. With two files of 8,000 rows each, the second is hundreds of
times faster. `coalesce` gives the 0 that `count(*)` returns for a row that has no match in the
second file.
